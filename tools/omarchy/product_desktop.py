"""Status notifier and application shortcut for the Omarchy desktop."""

import json
import os
from pathlib import Path
import shlex
import shutil
import socket
import subprocess

from gi.repository import Gdk, Gio, GLib, Gtk


DEFAULT_SHORTCUT = "<Control><Alt>d"
NOTIFIER = "org.kde.StatusNotifierItem"
WATCHER = "org.kde.StatusNotifierWatcher"
MENU = "com.canonical.dbusmenu"
FILE_ACTION = 1
QUIT_ACTION = 2

INTERFACES = """
<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
  </interface>
  <interface name="com.canonical.dbusmenu">
    <property name="Version" type="u" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconThemePath" type="as" access="read"/>
    <method name="GetLayout">
      <arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/>
      <arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg type="ai" direction="in"/><arg type="as" direction="in"/><arg type="a(ia{sv})" direction="out"/>
    </method>
    <method name="GetProperty">
      <arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/>
    </method>
    <method name="Event">
      <arg type="i" direction="in"/><arg type="s" direction="in"/>
      <arg type="v" direction="in"/><arg type="u" direction="in"/>
    </method>
    <method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
    <signal name="LayoutUpdated"><arg type="u"/><arg type="i"/></signal>
  </interface>
</node>
"""


class StatusTray:
    def __init__(self, app, translate):
        self.app = app
        self.translate = translate
        self.revision = 1
        self.available = False
        self.objects = []
        self.watch = 0
        self.bus = app.get_dbus_connection()
        if self.bus is None:
            return
        interfaces = Gio.DBusNodeInfo.new_for_xml(INTERFACES)
        for name, path in ((NOTIFIER, "/StatusNotifierItem"), (MENU, "/MenuBar")):
            self.objects.append(self.bus.register_object(path, interfaces.lookup_interface(name),
                                                        self.call, self.property, None))
        self.watch = Gio.bus_watch_name_on_connection(self.bus, WATCHER, Gio.BusNameWatcherFlags.NONE,
                                                      self.register, self.disappeared)

    def register(self, bus, name, _owner):
        bus.call(name, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem",
                 GLib.Variant("(s)", ("/StatusNotifierItem",)), None, Gio.DBusCallFlags.NONE,
                 2000, None, self.registered)

    def registered(self, bus, result):
        try:
            bus.call_finish(result)
            self.available = True
        except GLib.Error:
            self.available = False

    def disappeared(self, *_args):
        self.available = False

    def property(self, _bus, _sender, _path, interface, key):
        properties = (
            {"Category": ("s", "ApplicationStatus"), "Id": ("s", "deskskim"), "Title": ("s", "DeskSkim"),
             "Status": ("s", "Active"), "IconName": ("s", self.app.get_application_id()),
             "ItemIsMenu": ("b", False), "Menu": ("o", "/MenuBar")}
            if interface == NOTIFIER else
            {"Version": ("u", 4), "TextDirection": ("s", "ltr"), "Status": ("s", "normal"),
             "IconThemePath": ("as", [])}
        )
        return GLib.Variant(*properties[key])

    def menu_properties(self, item, requested=()):
        labels = {FILE_ACTION: "文件", QUIT_ACTION: "退出"}
        if item == 0:
            props = {"children-display": GLib.Variant("s", "submenu")}
        elif item in labels:
            props = {"label": GLib.Variant("s", self.translate(labels[item])),
                     "visible": GLib.Variant("b", True), "enabled": GLib.Variant("b", True)}
        else:
            props = {}
        return {name: value for name, value in props.items() if not requested or name in requested}

    def call(self, _bus, _sender, _path, interface, method, parameters, invocation):
        args = parameters.unpack()
        value = None
        if interface == NOTIFIER:
            if method in ("Activate", "SecondaryActivate"):
                self.app.activate_action("files", None)
        elif method == "GetLayout":
            parent, depth, properties = args
            children = [GLib.Variant("(ia{sv}av)", (item, self.menu_properties(item, properties), []))
                        for item in (FILE_ACTION, QUIT_ACTION)] if parent == 0 and depth != 0 else []
            value = GLib.Variant("(u(ia{sv}av))",
                                 (self.revision, (parent, self.menu_properties(parent, properties), children)))
        elif method == "GetGroupProperties":
            items, properties = args
            value = GLib.Variant("(a(ia{sv}))",
                                 ([(item, self.menu_properties(item, properties))
                                   for item in items or (0, FILE_ACTION, QUIT_ACTION)],))
        elif method == "GetProperty":
            prop = self.menu_properties(args[0]).get(args[1])
            value = GLib.Variant("(v)", (prop or GLib.Variant("s", ""),))
        elif method == "AboutToShow":
            value = GLib.Variant("(b)", (False,))
        elif method == "Event" and args[1] == "clicked":
            action = {FILE_ACTION: "files", QUIT_ACTION: "quit"}.get(args[0])
            if action:
                self.app.activate_action(action, None)
        invocation.return_value(value)

    def language_changed(self):
        if self.bus:
            self.revision += 1
            self.bus.emit_signal(None, "/MenuBar", MENU, "LayoutUpdated", GLib.Variant("(ui)", (self.revision, 0)))

    def close(self):
        if self.watch:
            Gio.bus_unwatch_name(self.watch)
        for object_id in self.objects:
            self.bus.unregister_object(object_id)


class WindowShortcut:
    def __init__(self, app, client):
        self.app = app
        self.client = client
        self.path = client.HOME / "file-sharing-shortcut"
        self.accel = self.path.read_text().strip() if self.path.is_file() else DEFAULT_SHORTCUT
        self.bound = ""
        self.bind_description = "DeskSkim file sharing"
        self.hyprctl = shutil.which("hyprctl") if os.environ.get("HYPRLAND_INSTANCE_SIGNATURE") else None
        if not shutil.which("gapplication"):
            self.hyprctl = None
        self.events = None
        self.watch = 0
        try:
            self.apply(self.accel)
            self.watch_config_reload()
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            self.app.set_accels_for_action("app.files", [self.accel] if self.accel else [])
            print(f"DeskSkim file sharing shortcut: {error}")

    def hypr(self, *arguments):
        return subprocess.run([self.hyprctl, *arguments], check=True, capture_output=True, text=True, timeout=2).stdout

    @staticmethod
    def chord(accel):
        valid, key, mods = Gtk.accelerator_parse(accel)
        modifiers = [(Gdk.ModifierType.CONTROL_MASK, "CTRL", 4), (Gdk.ModifierType.ALT_MASK, "ALT", 8),
                     (Gdk.ModifierType.SHIFT_MASK, "SHIFT", 1),
                     (Gdk.ModifierType.SUPER_MASK | Gdk.ModifierType.META_MASK, "SUPER", 64)]
        names = [name for flag, name, _bit in modifiers if flag & mods]
        if not valid or not ({"CTRL", "ALT", "SUPER"} & set(names)):
            raise ValueError("请使用 Ctrl、Alt 或系统修饰键加一个支持的按键。")
        name = Gdk.keyval_name(key)
        if not name or not Gtk.accelerator_valid(key, mods):
            raise ValueError("请使用 Ctrl、Alt 或系统修饰键加一个支持的按键。")
        return " + ".join([*names, name.upper() if len(name) == 1 else name]), name.casefold(), sum(
            bit for flag, _name, bit in modifiers if flag & mods)

    def evaluate(self, expression):
        response = self.hypr("eval", expression).strip()
        if response != "ok":
            raise ValueError(response)

    def apply(self, accel):
        chord, key, mask = self.chord(accel) if accel else ("", "", 0)
        if not self.hyprctl:
            self.app.set_accels_for_action("app.files", [accel] if accel else [])
            return
        binds = json.loads(self.hypr("-j", "binds"))
        matching = [bind for bind in binds if not bind["submap"] and bind["key"].casefold() == key
                    and bind["modmask"] == mask]
        if accel and any(bind.get("description") != self.bind_description for bind in matching):
            raise ValueError("文件共享快捷键已被占用，请更换快捷键。")
        if accel and not matching:
            command = shlex.join(["gapplication", "action", self.app.get_application_id(), "files"])
            self.evaluate(f"hl.bind({json.dumps(chord)}, hl.dsp.exec_cmd({json.dumps(command)}), "
                          f"{{description={json.dumps(self.bind_description)}}})")
        if self.bound and self.bound != chord:
            self.remove_binding(binds)
        self.bound = chord
        self.app.set_accels_for_action("app.files", [])

    def remove_binding(self, binds):
        if not self.bound:
            return
        _, key, mask = self.chord(self.accel)
        matching = [bind for bind in binds if not bind["submap"] and bind["key"].casefold() == key
                    and bind["modmask"] == mask]
        if matching and all(bind.get("description") == self.bind_description for bind in matching):
            self.evaluate(f"hl.unbind({json.dumps(self.bound)})")

    def save(self, accel):
        self.apply(accel)
        try:
            self.client.write_private(self.path, accel.encode())
        except OSError:
            # remove_binding uses the current accelerator to identify our registration.
            previous, self.accel = self.accel, accel
            self.apply(previous)
            self.accel = previous
            raise
        self.accel = accel

    def watch_config_reload(self):
        if not self.hyprctl:
            return
        path = Path(os.environ["XDG_RUNTIME_DIR"], "hypr", os.environ["HYPRLAND_INSTANCE_SIGNATURE"], ".socket2.sock")
        connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            connection.connect(str(path))
        except OSError:
            connection.close()
            return
        connection.setblocking(False)
        self.events = connection
        self.pending = b""
        self.watch = GLib.io_add_watch(connection.fileno(), GLib.PRIORITY_DEFAULT,
                                      GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, self.compositor_event)

    def compositor_event(self, _fd, condition):
        if condition & (GLib.IO_HUP | GLib.IO_ERR):
            self.watch = 0
            return False
        self.pending += self.events.recv(8192)
        *lines, self.pending = self.pending.split(b"\n")
        if b"configreloaded>>" in lines:
            try:
                self.apply(self.accel)
            except (ValueError, OSError, subprocess.SubprocessError) as error:
                print(f"DeskSkim file sharing shortcut: {error}")
        return True

    def close(self):
        if self.watch:
            GLib.source_remove(self.watch)
        if self.events:
            self.events.close()
        if self.bound:
            try:
                self.remove_binding(json.loads(self.hypr("-j", "binds")))
            except (ValueError, OSError, subprocess.SubprocessError):
                pass
