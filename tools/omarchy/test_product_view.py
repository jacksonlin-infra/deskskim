"""Exercise the packaged receiver window on an isolated GTK display."""
import ast
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
CHINESE = re.compile("[\u4e00-\u9fff，。「」：（）]")


class TextTests(unittest.TestCase):
    def test_every_text_has_a_translation(self):
        messages = json.loads((HERE / "product-languages.json").read_text(encoding="utf-8"))
        for name in ("product_view.py", "product_desktop.py"):
            for node in ast.walk(ast.parse((HERE / name).read_text(encoding="utf-8"))):
                if isinstance(node, ast.Constant) and isinstance(node.value, str) and CHINESE.search(node.value):
                    if node.value != "简体中文":
                        self.assertIn(node.value, messages, name)


@unittest.skipUnless(os.environ.get("DESKSKIM_GTK_TEST_DISPLAY"), "requires an isolated GTK display")
class ReceiverWindowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from product_view import Gtk
        cls.app = Gtk.Application(application_id="org.deskskim.ReceiverUiTest")
        cls.app.register()
        # One certificate serves every profile, making one takes a while.
        import desk_client as client
        profile = tempfile.TemporaryDirectory()
        cls.addClassCleanup(profile.cleanup)
        with patch.object(client, "HOME", Path(profile.name)):
            cls.identity = client.identity().read_bytes()

    def setUp(self):
        import desk_client as client
        import product_view
        from product_view import ProductWindow
        self.client = client
        self.module = product_view
        profile = tempfile.TemporaryDirectory()
        self.addCleanup(profile.cleanup)
        self.home = Path(profile.name)
        self.enabled = {}

        def systemctl(*args, **_kwargs):
            if args[0] in ("enable", "disable"):
                self.enabled[args[1]] = args[0] + "d"
            return subprocess.CompletedProcess([], 0, self.enabled.get(args[1], "disabled") if args[0] == "is-enabled" else "inactive")

        for target in (patch.object(client, "HOME", self.home), patch.object(client, "audio_targets", return_value=[]),
                       patch.object(client, "call_user", side_effect=systemctl)):
            mock = target.start()
            self.addCleanup(target.stop)
        self.systemctl = mock
        self.home.joinpath("language").write_text("zh")
        client.write_private(self.home / "identity.pem", self.identity)
        self.window = ProductWindow

    def open(self, paired=True, **options):
        if paired:
            peer = {"host": "controller.local", "port": self.client.PRODUCT_PORT, "name": "omarchy", "fingerprint": "ab" * 32}
            self.client.write_private(self.home / "peer.json", json.dumps(peer).encode())
        self.client.write_private(self.home / "permissions.json", json.dumps(options).encode())
        view = self.window(self.app, self.client)
        view.window.present()
        self.addCleanup(lambda: view.close())
        self.settle()
        return view

    def settle(self, seconds=0.15):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if not self.module.GLib.MainContext.default().iteration(False):
                time.sleep(0.01)

    def wait_for(self, check):
        deadline = time.monotonic() + 3
        while not check() and time.monotonic() < deadline:
            self.settle(0.02)
        self.assertTrue(check())

    def close_others(self):
        for window in self.app.get_windows():
            window.deskskim_view.close()

    def saved(self, name):
        return json.loads((self.home / name).read_text())

    def texts(self, widget):
        Gtk = self.module.Gtk
        if isinstance(widget, Gtk.Label):
            yield widget.get_text()
        elif isinstance(widget, Gtk.Entry):
            yield widget.get_placeholder_text() or ""
        child = widget.get_first_child()
        while child:
            yield from self.texts(child)
            child = child.get_next_sibling()

    def test_file_sizes_match_the_other_systems(self):
        self.assertEqual([self.module.file_size_label(size) for size in (0, 1023, 73728, 65843472, 1610612736)],
                         ["0 B", "1023 B", "72 KB", "62.8 MB", "1.5 GB"])

    def test_navigation_follows_the_design(self):
        view = self.open()
        self.assertEqual(list(view.navigation), ["devices", "files", "settings"])
        self.assertEqual(list(view.sections), ["general", "permissions", "audio", "diagnostics", "advanced"])
        self.assertFalse(view.settings_navigation.get_visible())
        view.navigation["settings"].emit("clicked")
        self.assertTrue(view.settings_navigation.get_visible())
        self.assertEqual(view.pages.get_visible_child_name(), "general")
        view.sections["audio"].emit("clicked")
        view.navigation["files"].emit("clicked")
        self.assertFalse(view.settings_navigation.get_visible())
        view.navigation["settings"].emit("clicked")
        self.assertEqual(view.pages.get_visible_child_name(), "audio")
        view.arrange_width(700)
        self.assertFalse(view.wide_only[0].get_visible())
        view.arrange_width(1080)
        self.assertTrue(view.wide_only[0].get_visible())

    def test_connection_states(self):
        view = self.open(clipboard=True, capture=True, lock=True)
        self.assertEqual(view.home_title.get_text(), "还没有连接主控")
        self.assertTrue(view.toggle_connection.has_css_class("primary"))
        view.display_service("active", False, [])
        self.assertEqual(view.indicator.get_text(), "正在连接")
        view.display_service("active", False, [(0, "disconnected", "x")])
        self.assertEqual(view.home_title.get_text(), "与 controller.local 的连接断开了")
        view.display_service("active", True, [(0, "connected", "x")])
        view.display_peers({"self": "me", "host": "pc", "devices": {"pc": {"name": "Studio-PC", "os": "Windows", "caps": 12}}})
        self.assertEqual(view.home_title.get_text(), "正在使用 Studio-PC 的键鼠")
        self.assertEqual(view.connection_view.screens[0], ("Studio-PC", "Windows，主控", "已连接"))
        self.assertEqual(view.toggle_connection.get_label(), "断开连接")
        self.assertFalse(view.toggle_connection.has_css_class("primary"))
        self.assertEqual([text.get_text() for _mark, text in view.allowed],
                         ["剪贴板和截图", "接收文件（未允许）", "锁定这台电脑", "切换输入法（未允许）", "打开网页链接（未允许）"])

    def test_new_address_asks_to_compare_the_code(self):
        view = self.open(paired=False)
        self.assertFalse(view.toggle_connection.get_sensitive())
        view.address.set_text("controller.local")
        self.assertTrue(view.toggle_connection.get_sensitive())
        peer = {"host": "controller.local", "port": self.client.PRODUCT_PORT, "name": "omarchy", "fingerprint": "cd" * 32}
        with patch.object(self.client, "pairing_candidate", return_value=peer) as candidate, \
                patch.object(self.client, "issue", return_value=None):
            view.toggle_connection.emit("clicked")
            self.wait_for(lambda: hasattr(view, "pairing_sheet"))
            candidate.assert_called_once()
            self.assertFalse((self.home / "peer.json").exists())
            code = self.client.pairing_code(peer["fingerprint"], view.local)
            self.assertTrue(set(code.split("-")) <= set(self.texts(view.pairing_sheet.window)))
            view.pairing_sheet.answers.get_last_child().emit("clicked")
            self.wait_for(lambda: view.peer == peer)
        self.systemctl.assert_any_call("start", self.client.SERVICE, check=True)

    def test_changed_controller_identity_offers_pairing(self):
        view = self.open()
        view.display_service("active", False, [(0, "disconnected", "x")])
        self.assertFalse(view.changed_notice.get_visible())
        view.display_service("active", False, [(0, "identity-changed", "x")])
        self.assertEqual(view.home_title.get_text(), "controller.local 的身份已改变")
        self.assertTrue(view.changed_notice.get_visible())
        before = self.saved("peer.json")
        peer = dict(before, fingerprint="cd" * 32)
        with patch.object(self.client, "pairing_candidate", return_value=peer), \
                patch.object(self.client, "issue", return_value=None):
            view.pair_again.emit("clicked")
            self.wait_for(lambda: hasattr(view, "pairing_sheet"))
            self.assertIn("设备身份已改变，请重新核对。", list(self.texts(view.pairing_sheet.window)))
            # Nothing is trusted until the codes are confirmed.
            self.assertEqual(self.saved("peer.json"), before)
            view.pairing_sheet.answers.get_last_child().emit("clicked")
            self.wait_for(lambda: view.peer == peer)
        view.display_service("active", True, [(0, "connected", "x")])
        self.assertFalse(view.changed_notice.get_visible())

    def test_permissions_apply_at_once_and_wait_for_a_reconnect(self):
        view = self.open(clipboard=True, capture=True, lock=True)
        view.display_service("active", True, [(0, "connected", "x")])
        self.assertFalse(view.apply_bar.get_visible())
        self.systemctl.reset_mock()
        view.permissions["lock"].control.set_active(False)
        self.assertFalse(self.saved("permissions.json")["lock"])
        self.assertTrue(view.apply_bar.get_visible())
        self.assertIn("在那之前仍然有效", view.apply_text.get_text())
        view.permissions["lock"].control.set_active(True)
        self.assertFalse(view.apply_bar.get_visible())
        view.permissions["clipboard"].control.set_active(False)
        self.assertFalse(view.permissions["capture"].get_visible())
        self.assertFalse(self.saved("permissions.json")["capture"])
        # Receiving files needs no reconnect.
        view.permissions["clipboard"].control.set_active(True)
        view.permissions["capture"].control.set_active(True)
        view.receive_files.set_selected(2)
        policy = self.saved("file-sharing/settings.json")
        self.assertEqual((policy["receiveFiles"], policy["directReceive"], policy["autoOpen"]), (True, True, False))
        self.assertFalse(view.apply_bar.get_visible())
        view.receive_links.control.set_active(True)
        self.assertTrue(self.saved("file-sharing/settings.json")["receiveLinks"])
        self.assertNotIn("stop", [call.args[0] for call in self.systemctl.call_args_list])

    def test_opening_settings_changes_nothing(self):
        view = self.open(clipboard=True, microphone=True, audio_target="deskskim-missing")
        before = {path: path.read_bytes() for path in self.home.rglob("*.json")}
        for key in view.sections:
            view.select_page(key)
            self.settle()
        self.assertEqual(before, {path: path.read_bytes() for path in self.home.rglob("*.json")})
        self.assertNotIn("enable", [call.args[0] for call in self.systemctl.call_args_list])
        self.assertNotIn("disable", [call.args[0] for call in self.systemctl.call_args_list])

    def test_microphone(self):
        view = self.open()
        view.select_page("audio")
        self.assertFalse(view.audio_check.get_visible())
        view.audio_target.set_selected(1)
        self.assertEqual((self.saved("permissions.json")["microphone"], self.saved("permissions.json")["audio_target"]), (True, ""))
        self.assertTrue(view.audio_check.get_visible())
        view.volume.set_value(150)
        self.assertEqual(self.client.audio_volume(), 150)
        self.home.joinpath("audio-active").write_text("60")
        view.show_received_level()
        self.assertEqual(view.sound_badge.level, 60)
        self.assertTrue(view.bar_sound.get_visible())

    def test_closing_leaves_nothing_running(self):
        # The playback devices arrive after the window is gone.
        view = self.open()
        view.select_page("audio")
        view.close()
        self.settle(0.05)
        context = self.module.GLib.MainContext.default()
        self.assertLess(sum(context.iteration(False) for _ in range(500)), 400)

    def test_startup_and_closing(self):
        view = self.open()
        for unit, row in view.startup.items():
            row.control.set_active(True)
            self.wait_for(lambda: self.enabled.get(unit) == "enabled")
        view.close_choice.buttons[False].emit("clicked")
        self.assertFalse(self.saved("ui.json")["closeToTray"])
        self.assertTrue(view.close_request(view.window))
        self.assertTrue(view.closed)

    def test_appearance(self):
        view = self.open()
        view.appearance.buttons["dark"].emit("clicked")
        self.assertTrue(self.module.theme.dark)
        self.assertIn("#171e25", self.module.theme.style_sheet())
        view.appearance.buttons["light"].emit("clicked")
        self.assertFalse(self.module.theme.dark)
        self.assertNotIn("@", self.module.theme.style_sheet())
        self.assertEqual(self.saved("ui.json")["appearance"], "light")
        settings = self.module.Gtk.Settings.get_default()
        if settings.find_property("gtk-font-rendering"):
            self.assertEqual(settings.get_property("gtk-font-rendering"), self.module.Gtk.FontRendering.MANUAL)

    def test_shortcut_recording(self):
        Gdk = self.module.Gdk
        view = self.open()
        view.select_page("general")
        view.shortcut_edit.emit("clicked")
        self.assertTrue(view.record_shortcut(None, Gdk.KEY_Control_L, 0, Gdk.ModifierType(0)))
        self.assertTrue(view.recording)
        view.record_shortcut(None, Gdk.KEY_x, 0, Gdk.ModifierType(0))
        self.assertTrue(view.recording)
        self.assertTrue(view.shortcut_row.detail.has_css_class("warn"))
        view.record_shortcut(None, Gdk.KEY_x, 0, Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.ALT_MASK)
        self.assertFalse(view.recording)
        view.shortcut_edit.emit("clicked")
        view.select_page("devices")
        self.assertFalse(view.recording)

    def test_incoming_files_and_cards(self):
        Gtk, Gio = self.module.Gtk, self.module.Gio
        view = self.open(files=True)
        # Nothing answers here, and an empty answer would take the devices away again.
        self.module.GLib.source_remove(view.timers.pop(1))
        self.module.GLib.source_remove(view.timers.pop(0))
        self.settle()
        receipt = {"id": "request", "key": "request", "stage": "waiting", "peer": "windows",
                   "name": "test.txt", "directory": str(self.home), "bytes": 0, "total": 10}
        view.display_peers({"fileReceipt": receipt})
        self.assertTrue(view.receipt_notice.get_visible() and view.file_badge.get_visible())
        self.assertEqual(view.pages.get_visible_child_name(), "files")
        # Opening the page asks once more.
        self.wait_for(lambda: not view.peer_polling)
        with patch.object(view, "peer_command") as command:
            view.receipt_accept.emit("clicked")
            command.assert_called_once_with({"op": "respondFile", "id": "request", "action": "receive"})
        transfer = {"stage": "receiving", "direction": "in", "peer": "windows", "name": "test.txt", "bytes": 4, "total": 10}
        view.display_peers({"fileReceipt": dict(receipt, stage="receiving"), "transfer": transfer})
        self.assertFalse(view.receipt_notice.get_visible() or view.file_badge.get_visible())
        self.assertTrue(view.file_task.get_visible())
        self.assertEqual(view.file_progress.get_fraction(), 0.4)

        view.display_peers({"self": "local", "devices": {"windows": {"name": "Windows", "caps": 8}}})
        # Not allowed to receive: dashed outline.
        self.assertTrue(view.file_cards_list[0].has_css_class("unavailable"))
        view.display_peers({"self": "local", "devices": {"windows": {"name": "Windows", "caps": 12, "links": True}}})
        self.assertFalse(view.file_cards_list[0].has_css_class("unavailable"))
        self.settle()
        view.clipboard.set("https://example.test/notes")
        self.wait_for(lambda: view.clip_text == "https://example.test/notes")
        self.assertTrue(view.file_links["windows"].get_sensitive())
        with patch.object(view, "peer_command") as command:
            view.file_links["windows"].emit("clicked")
            self.wait_for(lambda: command.called)
            self.assertEqual(command.call_args.args[0]["url"], "https://example.test/notes")
        view.display_peers({"linkResult": {"id": view.file_link_id, "result": "refused"}, "self": "local",
                            "devices": view.file_devices})
        self.assertEqual(view.file_states["windows"].get_text(), "对方拒绝打开链接")
        view.clipboard.set("plain text")
        self.wait_for(lambda: not view.clip_text)
        self.assertFalse(view.file_links["windows"].get_sensitive())

        # A dropped folder goes as a .zip.
        sent = []
        folder = self.home / "Sample.app"
        (folder / "Contents").mkdir(parents=True)
        (folder / "Contents" / "Info.plist").write_text("<plist/>")
        with patch.object(view, "peer_command", side_effect=sent.append):
            self.assertTrue(view.send_files([Gio.File.new_for_path(str(folder))], "windows"))
            self.wait_for(lambda: any(command["op"] == "send" for command in sent))
        command = next(command for command in sent if command["op"] == "send")
        self.assertTrue(command["path"].endswith("/Sample.app.zip"))

        received = self.home / "receipt.txt"
        received.write_text("test")
        view.file_records = [{"name": "receipt.txt", "time": 1796400000000, "total": 1024, "peer": "windows",
                              "direction": "in", "status": "已保存", "path": str(received)}]
        view.render_file_history()
        entry = view.file_history.get_first_child()
        self.assertEqual(entry.title.get_text(), "receipt.txt")
        self.assertEqual(entry.get_last_child().get_label(), "在文件夹中显示")
        view.file_search.set_text("unmatched")
        self.assertIn("没有匹配的文件。", list(self.texts(view.file_history)))

    def test_events_and_redacted_export(self):
        view = self.open()
        self.client.activity("connected", "private-host", "test")
        self.client.activity("audio-start", "private-host", "test")
        stamp = int(time.time() * 1000)
        for folder, row in (
            ("history", {"time": stamp, "direction": "in", "peer": "private-host", "status": "已保存", "name": "private-file.txt"}),
            ("activity", {"time": stamp, "type": "link", "direction": "out", "peer": "another-host", "status": "opened"}),
        ):
            self.client.write_private(view.file_config / folder / "test.json", json.dumps(row).encode())
        view.select_page("diagnostics")
        shown = " ".join(self.texts(view.events))
        for expected in ("private-host 已连接", "正在接收来自 private-host 的麦克风", "private-file.txt", "请求在 another-host 打开链接"):
            self.assertIn(expected, shown)
        exported = view.diagnostic_text()
        self.assertIn("设备 1", exported)
        for private in ("private-host", "private-file.txt", "another-host", "controller.local"):
            self.assertNotIn(private, exported)

    def test_advanced(self):
        view = self.open()
        view.name_entry.set_text("bad name")
        view.save_name()
        self.assertTrue(view.name_row.detail.has_css_class("warn"))
        view.name_entry.set_text("desk-two")
        view.save_name()
        self.assertEqual(self.saved("peer.json")["name"], "desk-two")
        self.assertEqual(self.saved("peer.json")["fingerprint"], "ab" * 32)
        sheet = view.manage_pairing()
        self.assertIn("配对码 " + self.client.pairing_code("ab" * 32, view.local), list(self.texts(sheet.window)))
        sheet.close()
        sheet = view.ask("标题", "说明", "重置", lambda: view.reset(self.client.clear_settings))
        self.assertTrue((self.home / "peer.json").exists())
        identity = self.home.joinpath("identity.pem").read_bytes()
        sheet.answers.get_last_child().emit("clicked")
        self.wait_for(lambda: view.closed)
        self.assertFalse((self.home / "peer.json").exists() or (self.home / "permissions.json").exists())
        self.assertNotEqual(self.home.joinpath("identity.pem").read_bytes(), identity)
        self.close_others()

    def test_english_has_no_chinese_left(self):
        view = self.open(clipboard=True, microphone=True)
        view.language.set_selected(2)
        self.wait_for(lambda: view.closed)
        self.assertEqual(self.home.joinpath("language").read_text(), "en")
        new = self.app.get_windows()[0]
        self.settle()
        left = [text for text in self.texts(new.get_child()) if CHINESE.search(text) and text != "简体中文"]
        self.assertEqual(left, [])
        self.close_others()


if __name__ == "__main__":
    unittest.main()
