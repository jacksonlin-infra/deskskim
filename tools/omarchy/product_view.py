"""Native GTK4 window of the DeskSkim receiver on Omarchy.

Pages, spacing and wording follow the receiver side of src/fork/product-ui/ProductView.cpp.
Colors and icons come from product_theme.
"""

from pathlib import Path
from datetime import date, datetime, timedelta
import json
import math
import locale
import time
import os
import re
import shutil
import socket
import subprocess
import threading
import unicodedata
from urllib.parse import urlsplit

import cairo
import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
gi.require_version("Pango", "1.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, GObject, Gtk, Pango, PangoCairo

import product_discovery
import product_phone
from product_desktop import DEFAULT_SHORTCUT, StatusTray, WindowShortcut
from product_theme import Glyph, theme


MESSAGES = json.loads(Path(__file__).with_name("product-languages.json").read_text(encoding="utf-8"))
CHINESE_BY_ENGLISH = {english: chinese for chinese, english in MESSAGES.items()}
LANGUAGE = "zh"
PROJECT = "https://github.com/jacksonlin-infra/deskskim"
MICROPHONE = "DeskSkim Microphone"
SECTIONS = (("general", "通用"), ("permissions", "权限"), ("audio", "声音"),
            ("diagnostics", "诊断"), ("advanced", "高级"))
NARROW = 860
CARD_WIDTH = (230, 320)
PHONE = "phone"  # stands for the phone where a computer has its identity
QR_SIZE = 222
QR_MARGIN = 4  # modules
PHONE_LIST_HEIGHT = 171
# The names dropped at once. The phone service turns down files one by one, so a long list has to reach it.
DROP_LIMIT = 64 * 1024
PHONE_DROP_LIMIT = 16 * 1024 * 1024
EVENT_HEIGHT = 37
VISIBLE_EVENTS = 9


def translate(message):
    return MESSAGES.get(message, message) if LANGUAGE == "en" else CHINESE_BY_ENGLISH.get(message, message)


def fill(message, *values):
    # In one pass, because a file name can contain %2 itself.
    return re.sub(r"%([1-9])", lambda mark: str(values[int(mark[1]) - 1]) if int(mark[1]) <= len(values) else mark[0],
                  translate(message))


def label(text, *styles, wrap=True, **kwargs):
    widget = Gtk.Label(label=text, xalign=0, wrap=wrap, **kwargs)
    if wrap:
        widget.set_wrap_mode(Pango.WrapMode.WORD_CHAR)
    for style in styles:
        widget.add_css_class(style)
    return widget


def vertical(spacing=0, *styles):
    box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=spacing)
    for style in styles:
        box.add_css_class(style)
    return box


def hbox(spacing=8, *styles):
    box = Gtk.Box(spacing=spacing)
    for style in styles:
        box.add_css_class(style)
    return box


def add(box, *widgets):
    for widget in widgets:
        box.append(widget)
    return box


def empty(box):
    while child := box.get_first_child():
        box.remove(child)


def name_widget(widget, name):
    widget.update_property([Gtk.AccessibleProperty.LABEL], [name])
    return widget


def button(text, *styles):
    widget = Gtk.Button(label=text, valign=Gtk.Align.CENTER)
    for style in styles:
        widget.add_css_class(style)
    return widget


def set_primary(widget, primary):
    (widget.add_css_class if primary else widget.remove_css_class)("primary")


def ordinary_key(key):
    """Letters, digits, space and keys without a character. The same ones as ordinaryKey() in ProductView.cpp."""
    if Gdk.keyval_name(key).startswith(("KP_", "dead_")):
        return False
    character = chr(Gdk.keyval_to_unicode(key))
    return character in " 0123456789" or character.isalpha() or unicodedata.category(character) == "Cc"


def dot():
    widget = Gtk.Box(valign=Gtk.Align.CENTER, halign=Gtk.Align.CENTER)
    widget.add_css_class("dot")
    return widget


def set_tone(widget, tone):
    for other in ("live", "warn"):
        if other == tone:
            widget.add_css_class(other)
        else:
            widget.remove_css_class(other)


def card(page):
    box = vertical(0, "card")
    page.append(box)
    return box


def line(parent, title, description="", control=None):
    """One edge-to-edge row of a card. The title and description stay reachable for updates."""
    row = hbox(16, "line")
    row.words = vertical(1)
    row.words.set_hexpand(True)
    row.words.set_valign(Gtk.Align.CENTER)
    row.title = label(title, "item-title")
    row.detail = label(description, "soft")
    row.detail.set_visible(bool(description))
    add(row.words, row.title, row.detail)
    row.append(row.words)
    if control:
        control.set_valign(Gtk.Align.CENTER)
        name_widget(control, title)
        row.append(control)
    parent.append(row)
    return row


def describe(row, text):
    row.detail.set_text(text)
    row.detail.set_visible(bool(text))


def bullet(text):
    return add(hbox(8), label("•", wrap=False, valign=Gtk.Align.START), label(text, hexpand=True))


class TransferRow(Gtk.Box):
    """One file on its way: name, what is happening, how far it got, and what can be done about it."""

    def __init__(self, width):
        super().__init__(spacing=16)
        self.add_css_class("transfer")
        # One line for a name of any length. The middle gives way, so the extension stays readable.
        self.title = label("", "item-title", wrap=False, ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.detail = label("", "soft")
        words = add(vertical(1), self.title, self.detail)
        words.set_hexpand(True)
        words.set_valign(Gtk.Align.CENTER)
        self.progress = Gtk.ProgressBar(valign=Gtk.Align.CENTER)
        self.progress.set_size_request(width, -1)
        name_widget(self.progress, translate("文件传输进度"))
        self.actions = hbox(8)
        add(self, words, self.progress, self.actions)

    def set_file(self, name, detail):
        self.title.set_text(name)
        self.title.set_tooltip_text(name)
        self.detail.set_text(detail)

    def set_progress(self, visible, sent=0, total=0):
        self.progress.set_visible(visible)
        self.progress.set_fraction(max(0, min(1, sent / total)) if total else 0)


class PhoneRows:
    """The files of the phone, one row each, below whatever the box holds already."""

    def __init__(self, session, box, finished):
        self.session, self.box, self.finished = session, box, finished
        self.above = box.get_last_child()
        self.rows = {}

    def refresh(self):
        # Until a phone is connected, the QR window says what will be waiting.
        items = [item for item in (self.session.items() if self.session.linked else [])
                 if self.finished or item.stage not in (product_phone.FINISHED, product_phone.FAILED)]
        for key in self.rows.keys() - {item.key for item in items}:
            self.box.remove(self.rows.pop(key))
        previous = self.above
        for item in items:
            row = self.rows.get(item.key)
            if not row:
                row = self.rows[item.key] = self.make(item.key)
                self.box.append(row)
            name_widget(row.again, fill("重新添加 %1", item.name))
            name_widget(row.cancel, fill("取消 %1", item.name))
            row.set_file(item.name, self.session.describe(item))
            row.set_progress(item.stage == product_phone.RUNNING, item.bytes, item.total)
            row.again.set_visible(item.stage == product_phone.CHANGED)
            row.cancel.set_visible(item.stage not in (product_phone.FINISHED, product_phone.FAILED))
            if row.get_prev_sibling() is not previous:
                self.box.reorder_child_after(row, previous)
            # Said outright, because :first-child does not notice when rows change places.
            (row.add_css_class if previous and previous.get_visible() else row.remove_css_class)("below")
            previous = row

    def make(self, key):
        row = TransferRow(84 if self.finished else 190)
        row.again, row.cancel = button(translate("重新添加")), button(translate("取消"))
        row.again.connect("clicked", lambda *_: self.session.add_again(key))
        row.cancel.connect("clicked", lambda *_: self.session.cancel(key))
        add(row.actions, row.again, row.cancel)
        return row


class Choice(Gtk.Box):
    """Two or three choices that stay visible side by side."""

    def __init__(self, options, selected, changed):
        super().__init__(valign=Gtk.Align.CENTER)
        self.add_css_class("choice")
        self.buttons = {}
        group = None
        for value, title in options:
            option = Gtk.ToggleButton(label=title)
            if group:
                option.set_group(group)
            group = group or option
            option.set_active(value == selected)
            option.connect("clicked", lambda _button, chosen=value: changed(chosen))
            self.buttons[value] = option
            self.append(option)


class Sheet:
    """Dialogs share one frame: a heading, the content, and the answers at the bottom right."""

    def __init__(self, parent, title, heading="", width=470):
        self.window = Gtk.Window(transient_for=parent, modal=True, title=title, resizable=False,
                                 destroy_with_parent=True)
        self.window.add_css_class("deskskim-product")
        self.heading = label(heading or title, "page-title")
        self.titles = add(vertical(4), self.heading)  # a line below the heading goes here
        self.body = vertical(14)
        self.answers = hbox(8)
        self.answers.set_halign(Gtk.Align.END)
        self.answers.set_margin_top(6)
        outer = add(vertical(14, "sheet"), self.titles, self.body, self.answers)
        outer.set_size_request(width, -1)
        self.window.set_child(outer)
        keys = Gtk.EventControllerKey()
        keys.connect("key-pressed", lambda _keys, key, *_: key == Gdk.KEY_Escape and (self.close() or True))
        self.window.add_controller(keys)

    def close(self):
        self.window.destroy()

    def answer(self, title, *styles, action=None):
        control = button(title, *styles)

        def clicked(_button):
            self.close()
            if action:
                action()

        control.connect("clicked", clicked)
        self.answers.append(control)
        return control

    def present(self):
        self.window.present()
        return self


class QrCode(Gtk.DrawingArea):
    """Dark on white in every theme, with the margin that cameras need."""

    def __init__(self):
        super().__init__(content_width=QR_SIZE, content_height=QR_SIZE, valign=Gtk.Align.START)
        name_widget(self, translate("二维码"))
        self.rows = ()
        self.set_draw_func(self.draw)

    def show(self, rows):
        if rows != self.rows:
            self.rows = rows
            self.queue_draw()

    def draw(self, _area, cr, width, height):
        cr.arc(width - 9.5, 9.5, 9, -math.pi / 2, 0)
        cr.arc(width - 9.5, height - 9.5, 9, 0, math.pi / 2)
        cr.arc(9.5, height - 9.5, 9, math.pi / 2, math.pi)
        cr.arc(9.5, 9.5, 9, math.pi, 3 * math.pi / 2)
        cr.close_path()
        cr.set_source_rgb(1, 1, 1)
        cr.fill_preserve()
        cr.set_source_rgb(*theme.rgb("line-strong"))
        cr.set_line_width(1)
        cr.stroke()
        if not self.rows:
            return
        # Whole device pixels keep the edges sharp.
        surface = self.get_native().get_surface()
        scale = surface.get_scale() if hasattr(surface, "get_scale") else self.get_scale_factor()
        count, size = len(self.rows), int(min(width, height) * scale)
        module = max(1, size // (count + 2 * QR_MARGIN))
        start = (size - module * count) // 2
        cr.scale(1 / scale, 1 / scale)
        cr.set_antialias(cairo.ANTIALIAS_NONE)
        cr.set_source_rgb(0, 0, 0)
        for y, row in enumerate(self.rows):
            for x, value in enumerate(row):
                if value == "1":
                    cr.rectangle(start + x * module, start + y * module, module, module)
        cr.fill()


class PhoneDialog(Sheet):
    """Shows the QR code, then the files of the connected phone, then why it is over."""

    def __init__(self, view):
        super().__init__(view.window, translate("用手机扫码传文件"))
        self.view, self.session = view, view.phone
        self.closed = False
        self.note_timer = 0
        self.window.connect("close-request", lambda *_: self.close() or True)
        self.wanted = label("", wrap=False, ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.saved = label("", "soft")
        add(self.titles, self.wanted, self.saved)
        self.advice = label("")
        self.note = label("", "warn")
        self.note.set_visible(False)
        self.code_page, self.linked_page = self.build_code(), self.build_linked()
        add(self.body, self.code_page, self.linked_page, self.advice, self.note)

        self.safety = label("", "soft", hexpand=True, valign=Gtk.Align.CENTER)
        self.leave = button(translate("断开"))
        self.leave.connect("clicked", lambda *_: self.session.disconnect())
        self.shut = button(translate("关闭"))
        self.shut.connect("clicked", lambda *_: self.close())
        self.again = button(translate("重新显示二维码"), "primary")
        self.again.connect("clicked", lambda *_: self.session.begin())
        add(self.answers, self.safety, self.leave, self.shut, self.again)
        # A wrapped text asks for all of its length, which would make the window wider than the others.
        self.narrow(self.window.get_child())
        self.refresh()
        self.window.set_focus(self.shut)

    def narrow(self, widget):
        if isinstance(widget, Gtk.Label) and widget.get_wrap():
            widget.set_max_width_chars(1)
        child = widget.get_first_child()
        while child:
            if not isinstance(child, (Gtk.DropDown, Gtk.MenuButton)):
                self.narrow(child)
            child = child.get_next_sibling()

    def build_code(self):
        page = vertical(14)
        self.code = QrCode()
        self.warning = label(translate("手机会先提示连接不安全，照下面的步骤继续。"))
        self.waiting = label("", hexpand=True)
        status = add(hbox(7), dot(), self.waiting)
        status.set_vexpand(True)
        status.set_valign(Gtk.Align.END)
        hints = add(vertical(8), label(translate("手机和电脑连同一个 Wi-Fi，用相机扫一扫"), "section-title"),
                    add(vertical(1), label(translate("只给第一台扫码的手机用。"), "soft"),
                        label(translate("关掉窗口，二维码就失效。"), "soft")), self.warning, status)
        hints.set_hexpand(True)
        self.address = label("", "address", selectable=True)
        # The words on the buttons of the phone's warning page. Keep them here only, browsers change them.
        self.steps = add(vertical(6, "info-box"), bullet(translate("iPhone：点「显示详细信息」，再点「访问此网站」。")),
                         bullet(translate("安卓：点「高级」，再点「继续前往」。")))
        typed = add(vertical(6), add(vertical(2, "info-box"), label(translate("也可以在手机浏览器里输入"), "soft"), self.address),
                    self.steps)

        question = translate("手机连的是哪个网络")
        self.network_names = Gtk.StringList()
        self.network = name_widget(Gtk.DropDown(model=self.network_names, valign=Gtk.Align.CENTER), question)
        self.network.set_size_request(220, -1)
        self.network.connect("notify::selected", lambda *_: self.pick_network())
        self.network_row = add(hbox(12), label(question, hexpand=True), self.network)

        arrow = Glyph("fold", 14)
        fold = Gtk.ToggleButton(child=add(hbox(8), label(translate("手机打不开？"), wrap=False), arrow), halign=Gtk.Align.START)
        for style in ("text-link", "inline"):
            fold.add_css_class(style)
        self.firewall_command = label("", "item-title", selectable=True, hexpand=True)
        copy = name_widget(button(translate("复制")), translate("复制命令"))
        copy.connect("clicked", lambda *_: self.view.clipboard.set(self.firewall_command.get_text()))
        self.firewall = add(vertical(6), bullet(translate("这台电脑开着 ufw 防火墙。在终端运行下面这行，手机才连得上：")),
                            add(hbox(8), self.firewall_command, copy))
        help_box = add(vertical(6, "info-box"), bullet(translate("换到同一个 Wi-Fi，不要用访客网络。")),
                       bullet(translate("手机先关掉 VPN。")), bullet(translate("用系统相机扫，不要用微信。")), self.firewall)
        help_box.set_visible(False)

        def toggled(_button):
            help_box.set_visible(fold.get_active())
            arrow.show("unfold" if fold.get_active() else "fold")

        fold.connect("toggled", toggled)
        self.fold = fold
        return add(page, add(hbox(20), self.code, hints), typed, self.network_row, add(vertical(6), fold, help_box))

    def build_linked(self):
        choose = self.view.file_chooser(PHONE)
        choose.add_css_class("primary")
        choose.set_halign(Gtk.Align.CENTER)
        invitation = label(translate("把文件拖到这里，发给手机"))
        invitation.set_xalign(0.5)
        invitation.set_justify(Gtk.Justification.CENTER)
        inside = add(vertical(12), invitation, choose)
        inside.set_valign(Gtk.Align.CENTER)
        inside.set_vexpand(True)
        self.drop = add(vertical(0, "drop-zone"), inside)
        self.drop.set_size_request(-1, 148)
        self.view.accept_drops(self.drop, PHONE)

        content = vertical()
        self.rows = PhoneRows(self.session, content, finished=True)
        self.files = Gtk.ScrolledWindow(child=content, propagate_natural_height=True, max_content_height=PHONE_LIST_HEIGHT)
        self.files.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        self.files.set_overflow(Gtk.Overflow.HIDDEN)
        self.files.add_css_class("card")
        return add(vertical(14), self.drop, self.files,
                   label(fill("关掉这个窗口不会断开。关掉手机上的网页、电脑锁屏，或 %1 分钟没有传输，会自动断开。", product_phone.IDLE_MINUTES), "soft"))

    def close(self):
        if self.closed:
            return
        self.closed = True
        self.view.phone_dialog = None
        if self.note_timer:
            GLib.source_remove(self.note_timer)
        super().close()
        self.session.close_window()

    def pick_network(self):
        index = self.network.get_selected()
        if self.view.syncing or index >= len(self.session.networks):
            return
        network = self.session.networks[index][0]
        if network != self.session.network:
            self.view.save_ui(phoneNetwork=network)
            self.session.select_network(network)

    def refresh(self):
        session = self.session
        if session.state == product_phone.IDLE:
            self.close()
            return
        linked, ended = session.linked, session.state == product_phone.ENDED
        ending = session.ending() if ended else None
        self.heading.set_text(ending.title if ended else translate("手机不在网页上") if session.away else
                              fill("%1 已连接", session.phone) if linked else self.window.get_title())
        self.code_page.set_visible(not linked and not ended)
        self.linked_page.set_visible(linked)
        self.advice.set_visible(ended)
        self.advice.set_text(ending.advice if ended else "")
        self.saved.set_visible(linked)
        self.leave.set_visible(linked)
        self.again.set_visible(ended or session.away)
        # Going back to the page is the easier way, so a new code is only the alternative while the phone is away.
        set_primary(self.again, not session.away)
        self.wanted.set_visible(False)
        if linked:
            self.saved.set_text(translate("在手机上切回网页就能接着传。网页已经关掉的话，重新显示二维码再扫一次。") if session.away else
                                fill("手机发来的文件会保存到「%1」。", self.view.folder_label(self.view.file_receive_folder())))
            self.rows.refresh()
            self.files.set_visible(bool(self.rows.rows))
        elif not ended:
            self.refresh_code()
        told = not linked and not ended and bool(session.code.rows)
        self.safety.set_visible(told)
        self.answers.set_halign(Gtk.Align.FILL if told else Gtk.Align.END)

    def refresh_code(self):
        code = self.session.code
        self.code.show(code.rows)
        self.waiting.set_text(translate("正在等手机扫码" if code.rows else "正在准备二维码"))
        self.address.set_text(code.address)
        self.warning.set_visible(code.encrypted)
        self.steps.set_visible(code.encrypted)
        self.safety.set_text(translate("传输已加密。" if code.encrypted else
                                       "传输没有加密，只在信得过的 Wi-Fi 里使用。可以在「设置 → 权限」里打开加密。"))
        command = self.session.firewall_command()
        self.firewall.set_visible(bool(command))
        self.firewall_command.set_text(command)

        files = self.session.items()
        self.wanted.set_visible(bool(files))
        self.wanted.set_text(fill("扫码后就能下载 %1", files[0].name) if len(files) == 1 else
                             fill("扫码后就能下载 %1 个文件", len(files)))

        networks = self.session.networks
        self.network_row.set_visible(len(networks) > 1)
        titles = [fill("%1，%2", name, address) for _id, name, address in networks]
        chosen = next((index for index, row in enumerate(networks) if row[0] == self.session.network), Gtk.INVALID_LIST_POSITION)
        self.view.syncing = True
        try:
            if titles != [self.network_names.get_string(index) for index in range(self.network_names.get_n_items())]:
                self.network_names.splice(0, self.network_names.get_n_items(), titles)
            self.network.set_selected(chosen)
        finally:
            self.view.syncing = False

    def show_note(self, text, seconds=8):
        if self.note_timer:
            GLib.source_remove(self.note_timer)
            self.note_timer = 0
        self.note.set_text(text)
        self.note.set_visible(bool(text))

        def hide():
            self.note_timer = 0
            self.note.set_visible(False)
            return False

        if text and seconds:
            self.note_timer = GLib.timeout_add_seconds(seconds, hide)


class SoundBadge(Gtk.DrawingArea):
    """A round badge with five bars that rest in a wave shape and follow the level while sound arrives."""

    REST = (0.3, 0.55, 0.85, 0.55, 0.3)
    WEIGHT = (0.6, 0.85, 1.0, 0.85, 0.6)

    def __init__(self, diameter):
        super().__init__(content_width=diameter, content_height=diameter, valign=Gtk.Align.CENTER)
        self.update_property([Gtk.AccessibleProperty.LABEL], [translate("声音大小")])
        self.level = -1
        self.shown = 0.0
        self.phase = 0.0
        self.set_draw_func(self.draw)

    def set_level(self, level):
        self.level = max(-1, min(100, level))
        # Rise at once, fall gently, and keep the bars moving while there is sound.
        self.shown = max(max(0, self.level), self.shown - 12)
        if self.shown > 0:
            self.phase += 0.9
        self.queue_draw()

    def draw(self, _area, cr, width, height):
        receiving = self.level >= 0
        side = min(width, height) - 1
        cx, cy = width / 2, height / 2
        cr.set_source_rgb(*theme.rgb("accent" if receiving else "line"))
        cr.arc(cx, cy, side / 2, 0, 2 * math.pi)
        cr.fill()
        bar = max(1.5, side * 0.085)
        gap = bar * 0.85
        span = 5 * bar + 4 * gap
        tallest, shortest = side * 0.5, bar
        cr.set_source_rgb(*theme.rgb("accent-ink" if receiving else "off"))
        for index, (rest, weight) in enumerate(zip(self.REST, self.WEIGHT)):
            wobble = 0.75 + 0.25 * math.sin(self.phase + index * 1.3)
            sound = max(0.0, min(1.0, self.shown / 100 * weight * wobble))
            fraction = rest * 0.6 + (1 - rest * 0.6) * sound
            length = shortest + (tallest - shortest) * fraction
            x = cx - span / 2 + index * (bar + gap)
            top = cy - length / 2
            radius = bar / 2
            cr.new_sub_path()
            cr.arc(x + radius, top + radius, radius, math.pi, 2 * math.pi)
            cr.arc(x + radius, top + length - radius, radius, 0, math.pi)
            cr.close_path()
            cr.fill()


class ConnectionView(Gtk.DrawingArea):
    """The controller and this computer side by side, joined by a line. Only shown while they are connected."""

    def __init__(self):
        super().__init__(content_height=208, hexpand=True)
        self.screens = (("", "", ""), ("", "", ""))
        self.set_draw_func(self.draw)

    def show(self, host, system, name):
        state = translate("已连接")
        role = fill("%1，%2", system, translate("主控")) if system else translate("主控")
        screens = ((host, role, state), (name, fill("%1，%2", "Omarchy", translate("本机")), state))
        if screens != self.screens:
            self.screens = screens
            name_widget(self, fill("已连接到 %1", host))
            self.queue_draw()

    def rounded(self, cr, x, y, width, height, radius):
        cr.new_sub_path()
        cr.arc(x + width - radius, y + radius, radius, -math.pi / 2, 0)
        cr.arc(x + width - radius, y + height - radius, radius, 0, math.pi / 2)
        cr.arc(x + radius, y + height - radius, radius, math.pi / 2, math.pi)
        cr.arc(x + radius, y + radius, radius, math.pi, 3 * math.pi / 2)
        cr.close_path()

    def text(self, cr, x, y, width, value, size, color, bold=False, bottom=False):
        layout = self.create_pango_layout(value)
        font = self.get_pango_context().get_font_description().copy()
        font.set_absolute_size(size * Pango.SCALE)
        font.set_weight(Pango.Weight.SEMIBOLD if bold else Pango.Weight.NORMAL)
        layout.set_font_description(font)
        layout.set_width(int(max(0, width) * Pango.SCALE))
        layout.set_ellipsize(Pango.EllipsizeMode.END)
        cr.set_source_rgb(*theme.rgb(color))
        cr.move_to(x, y - layout.get_pixel_size()[1] if bottom else y)
        PangoCairo.show_layout(cr, layout)

    def draw(self, _area, cr, width, height):
        self.rounded(cr, 0.5, 0.5, width - 1, height - 1, 9)
        cr.set_source_rgb(*theme.rgb("desk"))
        cr.fill_preserve()
        cr.set_source_rgb(*theme.rgb("line"))
        cr.set_line_width(1)
        cr.stroke()
        side, gap = (41, 56) if width > 520 else (16, 28)
        screen = (width - 2 * side - gap) / 2
        top, tall = 35, height - 70
        middle = top + tall / 2
        cr.set_source_rgb(*theme.rgb("live-fill"))
        cr.set_line_width(4)
        cr.move_to(side + screen, middle)
        cr.line_to(side + screen + gap, middle)
        cr.stroke()
        for index, (name, system, state) in enumerate(self.screens):
            self.draw_screen(cr, side + index * (screen + gap), top, screen, tall, name, system, state)

    def draw_screen(self, cr, x, y, width, height, name, system, state):
        glass = height - 9
        self.rounded(cr, x + width * 0.32, y + height - 6, width * 0.36, 4, 2)
        cr.set_source_rgb(*theme.rgb("line-strong"))
        cr.fill()
        self.rounded(cr, x + 1, y + 1, width - 2, glass - 2, 6)
        cr.set_source_rgb(*theme.rgb("panel"))
        cr.fill_preserve()
        cr.set_source_rgb(*theme.rgb("line-strong"))
        cr.set_line_width(2)
        cr.stroke()
        inner = width - 26
        self.text(cr, x + 13, y + 10, inner, name, 14, "ink", bold=True)
        if system:
            self.text(cr, x + 13, y + 31, inner, system, 12, "soft")
        self.text(cr, x + 13, y + glass - 12, inner, state, 12, "ink", bottom=True)


def state_result(client, *args):
    return client.call_user(*args, capture_output=True, text=True).stdout.strip()


def file_size_label(total):
    size = max(0, total) if isinstance(total, int) else 0
    if size < 1024:
        return f"{size} B"
    for unit in ("KB", "MB", "GB"):
        size /= 1024
        if size < 1024 or unit == "GB":
            return f"{size:.1f}".removesuffix(".0") + f" {unit}"


class ProductWindow:
    def __init__(self, app, client, phone=None):
        global LANGUAGE
        self.client = client
        self.phone = phone or product_phone.PhoneSession(
            [str(client.companion("deskskim-phone"))], client.HOME / "file-sharing", fill, file_size_label)
        self.phone.owner = self
        self.phone_dialog = None
        language_file = client.HOME / "language"
        self.choice = language_file.read_text().strip() if language_file.is_file() else "system"
        LANGUAGE = (locale.getlocale()[0] or "en").split("_")[0] if self.choice == "system" else self.choice
        self.polling = False
        self.peer_polling = False
        self.clip_serial = 0
        self.clip_text = ""
        self.file_link_id = ""
        self.file_link_result = ""
        self.file_link_peer = ""
        self.closed = False
        self.recording = False
        self.busy = False
        self.syncing = False
        self.checked = False  # whether the service has said what it is doing
        self.running = False
        self.connected = False
        self.lost = False
        self.identity_changed = False
        self.narrow = None
        self.width = 0
        self.last_section = "general"
        self.finder = product_discovery.Finder(self.show_found_controller, self.show_found_controller, self.search_finished,
                                               deliver=GLib.idle_add)
        self.found = {}  # a line for each controller, by identity
        self.search_wanted = False
        self.trying = ""  # the address being asked for its pairing code
        self.peer = client.load_settings()
        self.local = client.local_fingerprint(client.identity())
        self.options = client.load_options()
        self.ui = self.load_ui()
        self.started_with = None
        theme.apply(self.ui.get("appearance", ""))

        self.window = Gtk.ApplicationWindow(application=app, title="DeskSkim")
        self.window.deskskim_view = self
        self.window.add_css_class("deskskim-product")
        self.window.set_default_size(1080, 760)
        self.window.set_size_request(480, 420)
        self.window.set_icon_name(client.APP_ID)
        self.pages = Gtk.Stack(hexpand=True, vexpand=True, hhomogeneous=False, vhomogeneous=False)
        workspace = vertical()
        workspace.set_hexpand(True)
        self.feedback = label("", "notice", selectable=True)
        self.feedback.set_margin_start(20)
        self.feedback.set_margin_end(20)
        self.feedback.set_margin_top(14)
        self.feedback.set_visible(False)
        add(workspace, self.make_bar(), self.feedback,
            add(hbox(0), self.make_settings_navigation(), self.pages), self.make_apply_bar())
        self.overlay = Gtk.Overlay(child=add(hbox(0), self.make_sidebar(), workspace))
        # Nothing to see: it only reports the width, so that the layout can follow it.
        sensor = Gtk.DrawingArea(can_target=False)
        sensor.connect("resize", lambda _area, width, _height: GLib.idle_add(self.arrange_width, width))
        self.overlay.add_overlay(sensor)
        self.window.set_child(self.overlay)

        for key, title, description, build in (
            ("devices", "", "", self.build_devices),
            ("files", "", "", self.build_files),
            ("general", "", "", self.build_general),
            ("permissions", "", "这里决定已配对的设备能对这台电脑做什么。每台电脑各自设置。", self.build_permissions),
            ("audio", "", "", self.build_audio),
            ("diagnostics", "", "", self.build_diagnostics),
            ("advanced", "", "大多数情况下不用改。", self.build_advanced),
        ):
            page = vertical(16 if key in ("devices", "files") else 12, "page")
            if description:
                page.append(label(translate(description), "soft"))
            build(page)
            scroll = Gtk.ScrolledWindow(child=page)
            scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
            self.pages.add_named(scroll, key)

        keys = Gtk.EventControllerKey()
        keys.set_propagation_phase(Gtk.PropagationPhase.CAPTURE)
        keys.connect("key-pressed", self.record_shortcut)
        self.window.add_controller(keys)
        self.clipboard = self.window.get_clipboard()
        self.clip_watcher = self.clipboard.connect("changed", lambda *_: self.refresh_file_clipboard())
        self.window.connect("notify::is-active", lambda *_: self.refresh_file_clipboard())
        self.window.connect("map", self.follow_window)
        self.window.connect("unmap", self.follow_window)
        if self.window.find_property("suspended"):
            # Covered, or on another workspace.
            self.window.connect("notify::suspended", self.follow_window)
        self.select_page("devices")
        self.refresh_connection()
        self.update_connection()
        self.timers = [GLib.timeout_add_seconds(2, self.update_connection), GLib.timeout_add(400, self.poll_files),
                       GLib.timeout_add(100, self.show_received_level)]
        theme.listeners.append(self.repaint)
        self.window.connect("close-request", self.close_request)
        self.phone_changed()

    # Settings that only concern this window.
    def load_ui(self):
        try:
            value = json.loads((self.client.HOME / "ui.json").read_text())
            return value if isinstance(value, dict) else {}
        except (OSError, ValueError):
            return {}

    def save_ui(self, **changes):
        self.ui.update(changes)
        try:
            self.client.write_private(self.client.HOME / "ui.json", json.dumps(self.ui).encode())
        except OSError as error:
            self.notify(str(error))

    def close_request(self, window):
        tray = getattr(window.get_application(), "deskskim_tray", None)
        if tray and tray.available and self.ui.get("closeToTray", True):
            if self.phone_dialog:
                self.phone_dialog.close()
            window.set_visible(False)
            return True
        self.close()
        return True

    def close(self):
        """Python still refers to the window, so it gets no destroy signal to clean up on."""
        if self.closed:
            return
        self.closed = True
        self.finder.stop()
        if self.phone_dialog:
            self.phone_dialog.close()
        # The window that takes over has the phone by now.
        if self.phone.owner is self:
            self.phone.quit()
        theme.listeners.remove(self.repaint)
        self.clipboard.disconnect(self.clip_watcher)
        for timer in self.timers:
            GLib.source_remove(timer)
        self.window.destroy()

    def rebuild(self):
        """Open the window again, after a change that reaches every text."""
        page = self.pages.get_visible_child_name()
        new = ProductWindow(self.window.get_application(), self.client, self.phone)
        new.select_page(page)
        new.window.present()
        self.close()
        tray = getattr(new.window.get_application(), "deskskim_tray", None)
        if tray:
            tray.language_changed()

    def repaint(self):
        self.connection_view.queue_draw()
        for badge in (self.sound_badge, self.bar_badge):
            badge.queue_draw()

    # Frame

    def make_sidebar(self):
        side = vertical(2, "sidebar")
        self.nav = side
        side.set_hexpand(False)
        side.set_size_request(172, -1)
        # Twice the shown size, so that it stays sharp on scaled displays.
        icon_path = str(Path(__file__).with_name("app-icon.png"))
        icon = Gtk.Image.new_from_paintable(Gdk.Texture.new_for_pixbuf(
            GdkPixbuf.Pixbuf.new_from_file_at_scale(icon_path, 52, 52, True)))
        icon.set_pixel_size(26)
        name = label("DeskSkim", "brand", wrap=False)
        brand = add(hbox(9), icon, name)
        brand.set_margin_start(8)
        brand.set_margin_bottom(16)
        side.append(brand)
        self.brand = brand
        self.wide_only = [name]
        self.navigation = {}
        group = None
        for key, title in (("devices", "连接"), ("files", "文件"), ("settings", "设置")):
            words = label(translate(title), wrap=False, hexpand=True)
            content = add(hbox(8), Glyph(key), words)
            if key == "files":
                self.file_badge = label("", "badge", wrap=False, valign=Gtk.Align.CENTER)
                self.file_badge.set_xalign(0.5)
                self.file_badge.set_visible(False)
                content.append(self.file_badge)
            toggle = Gtk.ToggleButton(child=content)
            toggle.add_css_class("nav")
            toggle.title = translate(title)
            name_widget(toggle, toggle.title)
            if group:
                toggle.set_group(group)
            group = group or toggle
            toggle.connect("clicked", lambda _button, page=key: self.select_page(page))
            self.wide_only.append(words)
            self.navigation[key] = toggle
            side.append(toggle)
        spacer = vertical()
        spacer.set_vexpand(True)
        rule = Gtk.Separator()
        identity = add(vertical(6, "identity"),
                       label(os.uname().nodename, "item-title", wrap=False, ellipsize=Pango.EllipsizeMode.END),
                       label(translate("本机是被控"), "soft", wrap=False))
        self.wide_only.extend((rule, identity))
        return add(side, spacer, rule, identity)

    def make_settings_navigation(self):
        box = vertical(1, "settings-navigation")
        box.set_size_request(156, -1)
        title = label(translate("设置"), "page-title")
        title.set_margin_bottom(14)
        box.append(title)
        self.sections = {}
        group = None
        for key, text in SECTIONS:
            if key == "diagnostics":
                rule = Gtk.Separator(margin_top=7, margin_bottom=7)
                box.append(rule)
            toggle = Gtk.ToggleButton(child=label(translate(text), wrap=False))
            toggle.add_css_class("nav")
            toggle.add_css_class("section")
            if group:
                toggle.set_group(group)
            group = group or toggle
            toggle.connect("clicked", lambda _button, page=key: self.select_page(page))
            self.sections[key] = toggle
            box.append(toggle)
        self.settings_navigation = box
        return box

    def make_bar(self):
        """The top bar only says what is happening right now."""
        self.state_dot = dot()
        self.indicator = label(translate("检查服务…"), wrap=False, hexpand=True, ellipsize=Pango.EllipsizeMode.END)
        self.bar_badge = SoundBadge(20)
        self.bar_sound = add(hbox(7), self.bar_badge, label(translate("正在接收麦克风"), wrap=False))
        self.bar_sound.set_visible(False)
        self.toggle_connection = button(translate("连接"), "primary")
        self.toggle_connection.connect("clicked", self.change_connection)
        return add(hbox(10, "chrome"), self.state_dot, self.indicator, self.bar_sound, self.toggle_connection)

    def make_apply_bar(self):
        self.apply_text = label("", hexpand=True)
        apply = button(translate("现在重连"), "primary")
        apply.connect("clicked", lambda *_: self.reconnect())
        self.apply_bar = add(hbox(10, "apply-bar"), self.apply_text, apply)
        self.apply_bar.set_visible(False)
        return self.apply_bar

    def arrange_width(self, width):
        """A narrow window keeps only the icons of the side bar."""
        if self.closed:
            return False
        self.width = width
        narrow = width < NARROW
        if narrow != self.narrow:
            self.narrow = narrow
            for widget in self.wide_only:
                widget.set_visible(not narrow)
            for toggle in self.navigation.values():
                toggle.set_tooltip_text(toggle.title if narrow else None)
            self.nav.set_size_request(54 if narrow else 172, -1)
            self.brand.set_margin_start(6 if narrow else 8)
            if narrow:
                self.nav.add_css_class("narrow")
            else:
                self.nav.remove_css_class("narrow")
        self.arrange_file_cards()
        return False

    def select_page(self, key):
        if key == "settings":
            key = self.last_section
        section = key in self.sections
        if section:
            self.last_section = key
            self.sections[key].set_active(True)
        if self.recording:
            self.set_recording(False)
        self.navigation["settings" if section else key].set_active(True)
        self.settings_navigation.set_visible(section)
        self.pages.set_visible_child_name(key)
        self.follow_window()
        if key == "diagnostics":
            self.render_events()
        elif key == "audio":
            self.refresh_audio_targets()
        elif key == "files":
            self.refresh_file_clipboard()
            self.poll_files()

    def notify(self, message):
        self.feedback.set_text(translate(message))
        self.feedback.set_visible(bool(message))

    def ask(self, title, text, action, callback):
        """Confirm something that cannot be undone."""
        sheet = Sheet(self.window, title)
        sheet.body.append(label(text))
        sheet.answer(translate("取消"))
        sheet.answer(action, "danger", action=callback)
        return sheet.present()

    # Connection state

    def update_connection(self):
        if self.polling or self.closed:
            return not self.closed
        self.polling = True
        self.peer_command({"op": "state"})
        threading.Thread(target=self.poll_service, daemon=True).start()
        return True

    def poll_service(self):
        try:
            fields = state_result(self.client, "show", self.client.SERVICE, "-p", "ActiveState", "-p", "InvocationID")
            values = dict(line.split("=", 1) for line in fields.splitlines() if "=" in line)
            status = values.get("ActiveState")
            invocation = values.get("InvocationID")
            links = self.client.activity(invocation=invocation, connection_only=True) if status == "active" and invocation else []
            connected = bool(links and links[0][1] == "connected")
        except (OSError, ValueError, subprocess.SubprocessError):
            status, connected, links = "", False, []
        GLib.idle_add(self.display_service, status, connected, links)

    def display_service(self, status, connected, links):
        self.polling = False
        if self.closed:
            return False
        self.follow_controller()
        self.checked = True
        self.running = status in {"active", "activating", "reloading"}
        self.connected = bool(connected)
        self.identity_changed = self.running and bool(links) and links[0][1] == "identity-changed"
        self.lost = self.running and not connected and bool(links)
        if not self.running:
            self.started_with = None
        elif self.started_with is None:
            # A service started by an older version has not said what it started with.
            self.started_with = self.client.active_settings() or self.client.core_settings(self.options, self.peer)
        self.refresh_connection()
        if self.pages.get_visible_child_name() == "diagnostics":
            self.render_events()
        return False

    def follow_controller(self):
        """Show the new address when the service found the paired controller there and saved it."""
        try:
            saved = self.client.load_settings()
        except (OSError, ValueError, KeyError):
            return
        old = self.peer.get("host")
        if self.busy or not saved or saved["host"] == old or {**self.peer, "host": saved["host"]} != saved:
            return
        self.peer = saved
        if self.address.get_text().strip().lower() == old:
            self.address.set_text(saved["host"])
        known = self.ui.get("knownHost")
        if isinstance(known, dict) and known.get("address") == old:
            self.save_ui(knownHost={**known, "address": saved["host"]})

    def host_name(self):
        address = self.peer.get("host", "")
        known = self.ui.get("knownHost", {})
        same = isinstance(known, dict) and address and known.get("address") == address
        return (known.get("name") or address, known.get("system", "")) if same else (address, "")

    def learn_controller(self, state):
        row = state.get("devices", {}).get(state.get("host", ""), {})
        if not self.connected or not row.get("name") or state.get("host") == state.get("self"):
            return
        known = {"address": self.peer.get("host", ""), "name": row["name"], "system": row.get("os", "")}
        if known != self.ui.get("knownHost"):
            self.save_ui(knownHost=known)
            self.refresh_connection()

    def refresh_connection(self):
        self.update_search()
        host, system = self.host_name()
        if self.connected:
            state, title = fill("已连接到 %1", host), fill("正在使用 %1 的键鼠", host)
            detail = "把鼠标移过屏幕边缘，就能回到主控。"
        elif self.identity_changed:
            state, title = translate("主控身份已改变"), fill("%1 的身份已改变", host)
            detail = "它的证书和配对时不一样，所以没有连接。"
        elif self.running:
            state = translate("连接断开，正在重试" if self.lost else "正在连接")
            title = fill("与 %1 的连接断开了" if self.lost else "正在连接 %1", host)
            detail = "正在自动重试。请确认主控已开机，并且正在共享。"
        else:
            state, title = translate("未连接"), translate("还没有连接主控")
            detail = "选一台主控，再核对两台电脑上的配对码。" if self.found else \
                "等它出现在列表里，或者直接填地址。" if self.searching() else "再找一次，或者直接填地址。"
        self.indicator.set_text(state)
        set_tone(self.state_dot, "live" if self.connected else "warn" if self.running else "")
        self.home_title.set_text(title)
        self.home_detail.set_text(translate(detail))
        self.changed_notice.set_visible(self.identity_changed)
        self.connection_view.set_visible(self.connected)
        if self.connected:
            self.connection_view.show(host, system, self.screen_name())
        self.refresh_found_controllers()
        self.toggle_connection.set_label(translate("断开连接" if self.running else "连接"))
        set_primary(self.toggle_connection, not self.running)
        self.refresh_address()
        self.refresh_allowed(host)
        self.refresh_returning()
        self.refresh_apply_bar()

    def refresh_address(self):
        filled = bool(self.address.get_text().strip())
        describe(self.address_row, translate("更换地址后，需要在两台电脑上重新核对配对码。" if self.connected else
                                             "列表里没有时，填主控「添加设备」里显示的地址。"))
        self.change_address.set_label(translate("更换" if self.connected or self.identity_changed else "连接"))
        self.pair_again.set_sensitive(not self.busy)
        self.change_address.set_sensitive(filled and not self.busy)
        self.toggle_connection.set_sensitive(not self.busy and (self.running or filled))

    def refresh_allowed(self, host):
        self.allowed_title.set_text(fill("%1 可以在这台电脑上做什么", host) if host else translate("主控可以在这台电脑上做什么"))
        clipboard = self.options["clipboard"]
        both = clipboard and not self.options["capture"]
        for (mark, text), (name, allowed) in zip(self.allowed, (
            ("剪贴板，截图未允许" if both else "剪贴板和截图", clipboard),
            ("接收文件", self.receive_mode() != "none"),
            ("锁定这台电脑", self.options["lock"]),
            ("切换输入法", self.options["ime"]),
            ("打开网页链接", self.file_policy().get("receiveLinks") is True),
        )):
            mark.show("yes" if allowed else "no")
            mark.remove_css_class("off" if allowed else "live")
            mark.add_css_class("live" if allowed else "off")
            text.set_text(translate(name) if allowed else fill("%1（未允许）", translate(name)))

    def refresh_apply_bar(self):
        """Changes the running connection has not picked up yet wait here until the user reconnects."""
        current = self.client.core_settings(self.options, self.peer)
        pending = self.running and bool(self.peer) and self.started_with is not None and self.started_with != current
        self.apply_bar.set_visible(pending)
        if pending:
            revoked = any(value is True and current.get(key) is False for key, value in self.started_with.items())
            self.apply_text.set_text(translate("有改动要重新连接主控后生效。") +
                                     (translate("刚关闭的权限在那之前仍然有效。") if revoked else ""))

    def perform(self, work, after=None):
        if self.busy:
            return
        self.busy = True
        self.pages.set_sensitive(False)
        self.toggle_connection.set_sensitive(False)

        def finished(result, error):
            self.busy = False
            if self.closed:
                return False
            self.pages.set_sensitive(True)
            self.notify(error or "")
            if after:
                after(result)
            self.refresh_address()
            self.update_connection()
            return False

        def run():
            result = error = None
            try:
                result = work()
            except (ValueError, OSError, subprocess.SubprocessError) as caught:
                error = str(caught)
            GLib.idle_add(finished, result, error)

        threading.Thread(target=run, name="deskskim-settings").start()

    def background(self, work, after):
        """For quick changes that should not block the pages."""
        def run():
            error = None
            try:
                work()
            except (ValueError, OSError, subprocess.SubprocessError) as caught:
                error = str(caught)
            GLib.idle_add(finished, error)

        def finished(error):
            if not self.closed:
                after()
                self.notify(error or "")
            return False

        threading.Thread(target=run, name="deskskim-settings").start()

    # Connection page

    def build_devices(self, page):
        self.home_title = label("", "page-title")
        self.home_detail = label("", "soft")
        self.connection_view = ConnectionView()
        self.pair_again = button(translate("重新配对"), "primary")
        self.pair_again.connect("clicked", lambda *_: self.probe_peer(self.peer["host"]))
        self.changed_notice = add(hbox(12, "notice"), label(translate(
            "如果你在主控上重装或重置过 DeskSkim，重新配对就好。如果没有，先别配对，查清原因。"), hexpand=True), self.pair_again)
        self.changed_notice.set_visible(False)
        add(page, add(vertical(), self.home_title, self.home_detail), self.changed_notice, self.connection_view)
        self.build_found_controllers(page)

        self.address = Gtk.Entry(text=self.peer.get("host", ""), width_chars=16, max_width_chars=20,
                                 placeholder_text=translate("主机名或 IP 地址"))
        self.change_address = button(translate("连接"))
        self.address_row = line(card(page), translate("主控地址"), "", self.address)
        self.address_row.append(self.change_address)
        self.address.connect("changed", lambda *_: self.refresh_address())
        self.address.connect("activate", lambda *_: self.connect_to_address())
        self.change_address.connect("clicked", lambda *_: self.connect_to_address())

        self.allowed_title = label("", "section-title", hexpand=True)
        edit = button(translate("修改权限"), "text-link")
        edit.connect("clicked", lambda *_: self.select_page("permissions"))
        grid = Gtk.Grid(row_spacing=18, column_spacing=8, column_homogeneous=False)
        grid.add_css_class("card")
        grid.add_css_class("permission-grid")
        self.allowed = []
        for index in range(5):
            mark, text = Glyph("no"), label("", "soft", hexpand=True)
            grid.attach(mark, index % 2 * 2, index // 2, 1, 1)
            grid.attach(text, index % 2 * 2 + 1, index // 2, 1, 1)
            self.allowed.append((mark, text))
        add(page, add(hbox(), self.allowed_title, edit), grid)

    # Controllers that are sharing on this network, shown until this computer is connected to one.
    # Finding the paired one again after its address changed is the work of the service.

    def build_found_controllers(self, page):
        self.search_again = button(translate("再找一次"), "text-link")
        self.search_again.connect("clicked", lambda *_: self.start_search())
        heading = add(hbox(), label(translate("找到的主控"), "section-title", hexpand=True), self.search_again)
        self.found_panel = add(vertical(16), heading)
        self.found_card = card(self.found_panel)
        self.none_found = line(self.found_card, "", translate("请确认主控正在共享，并且两台电脑在同一个网络。"))
        page.append(self.found_panel)

    def searching(self):
        return self.finder.searching or not self.checked

    def start_search(self):
        self.finder.start(self.peer.get("host", ""))
        self.refresh_connection()

    def follow_window(self, *_args):
        """Search only while the user can see the list."""
        if not self.closed and self.list_visible() != self.search_wanted:
            self.refresh_connection()

    def list_visible(self):
        suspended = self.window.find_property("suspended") and self.window.get_property("suspended")
        return (self.checked and not self.connected and self.pages.get_visible_child_name() == "devices" and
                self.window.get_mapped() and not suspended)

    def update_search(self):
        wanted = self.list_visible()
        if wanted == self.search_wanted:
            return
        self.search_wanted = wanted
        if wanted:
            self.keep_found_controllers(())
            self.finder.start(self.peer.get("host", ""))
        else:
            self.finder.stop()

    def search_finished(self):
        self.keep_found_controllers([controller.identity for controller in self.finder.controllers])
        self.refresh_connection()

    def show_found_controller(self, controller):
        """The name and the system are what the network said, so they are only shown as plain text."""
        row = self.found.get(controller.identity)
        if not row:
            row = self.found[controller.identity] = line(self.found_card, "")
            row.title.set_wrap(False)
            row.title.set_ellipsize(Pango.EllipsizeMode.END)
            row.connect_button = button(translate("连接"))
            row.connect_button.connect("clicked", lambda *_: self.connect_to_found(row))
            row.append(row.connect_button)
        row.address, row.port = controller.addresses[0], controller.port
        shown = row.address if row.port == self.client.PRODUCT_PORT else f"{row.address}:{row.port}"
        row.title.set_text(controller.name)
        row.title.set_tooltip_text(controller.name)
        describe(row, fill("%1，%2", controller.system, shown) if controller.system else shown)
        name_widget(row.connect_button, fill("连接 %1", controller.name))
        self.refresh_connection()

    def keep_found_controllers(self, identities):
        for identity in self.found.keys() - set(identities):
            self.found_card.remove(self.found.pop(identity))

    def refresh_found_controllers(self):
        self.found_panel.set_visible(not self.connected)
        searching = self.searching()
        self.none_found.set_visible(not self.found)
        self.none_found.title.set_text(translate("正在找主控…" if searching else "没有找到主控"))
        # With an empty list the card says it already. The button keeps its place, so that nothing moves.
        self.search_again.set_opacity(1 if self.found or not searching else 0)
        self.search_again.set_sensitive(not searching)
        self.search_again.set_label(translate("正在找…" if searching else "再找一次"))
        trying = self.trying or (self.peer.get("host") if self.running and not self.identity_changed else "")
        paired = product_discovery.identity_of(self.peer["fingerprint"]) if trying and trying == self.peer.get("host") else ""
        for identity, row in self.found.items():
            chosen = row.port == self.client.PRODUCT_PORT and (row.address == trying or identity == paired)
            row.connect_button.set_label(translate("正在连接" if chosen else "连接"))
            row.connect_button.set_sensitive(not chosen)
            set_primary(row.connect_button, len(self.found) == 1 and not self.running)

    def connect_to_found(self, row):
        if row.port != self.client.PRODUCT_PORT:
            self.notify(fill("这台主控使用端口 %1。Omarchy 只能连接使用端口 %2 的主控。", row.port, self.client.PRODUCT_PORT))
            return
        self.address.set_text(row.address)
        self.connect_to_address(listed=True)

    def screen_name(self):
        return self.peer.get("name") or self.ui.get("name") or os.uname().nodename

    def connect_to_address(self, listed=False):
        address = self.address.get_text().strip()
        if not address or self.busy:
            return
        known = bool(self.peer) and address.lower() == self.peer["host"]
        if known and self.identity_changed:
            self.probe_peer(address)
        elif known and self.running:
            self.address.grab_focus()
            self.address.select_region(0, -1)
        elif known and not listed:
            self.perform(self.start_service)
        else:
            self.probe_peer(address, listed)

    def start_service(self):
        problem = self.client.issue(os.environ)
        if problem:
            raise problem
        self.client.call_user("start", self.client.SERVICE, check=True)

    def stop_service(self):
        self.client.call_user("stop", self.client.SERVICE, check=True)

    def change_connection(self, _button):
        if self.running:
            self.perform(self.stop_service)
        else:
            self.connect_to_address()

    def reconnect(self):
        def work():
            self.stop_service()
            self.start_service()

        def done(_result):
            self.started_with = None

        self.perform(work, done)

    def probe_peer(self, address, listed=False):
        def work():
            peer = self.client.pairing_candidate(address, self.client.PRODUCT_PORT, self.screen_name())
            paired = bool(self.peer) and peer["fingerprint"] == self.peer["fingerprint"]
            # Someone may have removed this computer there. Then the controller asks again, and the code is needed here too.
            return peer, paired and self.client.controller_accepts(peer)

        def done(result):
            peer, accepted = result or (None, False)
            if accepted:
                self.use_paired(peer, listed)
            elif peer:
                self.confirm_pairing(peer)
            else:
                self.show_trying("")

        self.show_trying(address)
        self.perform(work, done)

    def use_paired(self, peer, listed):
        """The paired controller, maybe at another address. It accepts this computer and shows no code, so there is nothing to compare."""
        def work():
            problem = self.client.issue(os.environ)
            if problem:
                raise problem
            self.stop_service()
            if listed:  # a name that was typed once stays
                self.client.use_address(self.peer, peer["host"])
            else:
                self.client.write_private(self.client.HOME / "peer.json", json.dumps(peer).encode())
            self.client.call_user("start", self.client.SERVICE, check=True)

        self.perform(work, self.refresh_saved_peer)

    def show_trying(self, address):
        self.trying = address
        if not self.closed:
            self.refresh_found_controllers()

    def confirm_pairing(self, peer):
        sheet = Sheet(self.window, translate("配对"), translate("两台电脑显示的码一样吗？"))
        if self.peer and self.peer["host"] == peer["host"] and self.peer["fingerprint"] != peer["fingerprint"]:
            sheet.body.append(label(translate("设备身份已改变，请重新核对。"), "notice"))
        sheet.body.append(label(fill("正在与 %1 配对。请看一眼主控的屏幕。", peer["host"]), "soft"))
        sheet.body.append(self.pairing_blocks(self.client.pairing_code(peer["fingerprint"], self.local)))
        refuse = sheet.answer(translate("不一样，取消"), "danger")
        sheet.answer(translate("一样，允许连接"), "primary", action=lambda: self.save_peer(peer))
        sheet.window.set_focus(refuse)
        sheet.window.connect("unmap", lambda *_: self.show_trying(""))
        self.pairing_sheet = sheet.present()

    @staticmethod
    def pairing_blocks(code):
        blocks = hbox(8)
        blocks.set_homogeneous(True)
        for part in code.split("-"):
            block = label(part, "pairing-block", wrap=False)
            block.set_xalign(0.5)
            blocks.append(block)
        return blocks

    def save_peer(self, peer):
        def work():
            problem = self.client.issue(os.environ)
            if problem:
                raise problem
            self.stop_service()
            self.client.write_private(self.client.HOME / "peer.json", json.dumps(peer).encode())
            self.client.activity("paired", peer["host"])
            self.client.call_user("start", self.client.SERVICE, check=True)

        self.show_trying(peer["host"])
        self.perform(work, self.refresh_saved_peer)

    def refresh_saved_peer(self, _result=None):
        self.peer = self.client.load_settings()
        self.trying = ""
        self.started_with = None
        if self.peer:
            self.address.set_text(self.peer["host"])
        self.refresh_connection()

    # Files page

    def build_files(self, page):
        self.file_config = self.client.HOME / "file-sharing"
        self.file_devices = {}
        self.file_self = None
        self.file_links = {}
        self.file_states = {}
        self.file_cards_list = []
        self.file_history_stamp = None
        self.file_records = []
        self.file_packing = False
        self.file_message_timer = 0
        self.file_last_status = None
        self.file_receipt = {}
        self.client.clear_old_packages()

        words = add(vertical(), label(translate("发送文件"), "page-title"),
                    label(fill("把文件或文件夹拖到一台设备上，或点选文件。文件夹会先压缩成 .zip，单个文件最大 %1。",
                               file_size_label(self.client.FILE_LIMIT)), "soft"))
        words.set_hexpand(True)
        folder = button(translate("打开接收文件夹"))
        folder.connect("clicked", lambda *_: self.open_file_folder())
        page.append(add(hbox(16), words, folder))

        # A file that needs an answer waits at the top of the page.
        self.receipt_title = label("", "item-title")
        self.receipt_details = label("")
        words = add(vertical(), self.receipt_title, self.receipt_details)
        words.set_hexpand(True)
        self.receipt_refuse = button(translate("拒绝"))
        self.receipt_accept = button(translate("接收"), "primary")
        self.receipt_refuse.connect("clicked", lambda *_: self.answer_file("reject"))
        self.receipt_accept.connect("clicked", lambda *_: self.answer_file("receive"))
        self.receipt_notice = add(hbox(12, "notice"), words, self.receipt_refuse, self.receipt_accept)
        name_widget(self.receipt_notice, translate("文件接收"))
        self.receipt_notice.set_visible(False)

        # Cards keep one width and line up from the left, up to three a row. The phone is always the last one.
        self.file_cards = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, max_children_per_line=3,
                                      min_children_per_line=1, homogeneous=True, row_spacing=12, column_spacing=12,
                                      halign=Gtk.Align.START)
        self.phone_card = self.make_phone_card()
        self.phone_slot = Gtk.FlowBoxChild(child=self.phone_card)
        self.file_cards.append(self.phone_slot)
        self.file_empty = label("", "soft")

        # Computers exchange one file at a time. Every file of the phone has a row of its own below it.
        self.peer_row = TransferRow(190)
        cancel = name_widget(button(translate("取消")), translate("取消传输"))
        cancel.connect("clicked", lambda *_: self.peer_command({"op": "cancel"}))
        self.peer_row.actions.append(cancel)
        self.peer_row.set_visible(False)
        task_card = add(vertical(0, "card"), self.peer_row)
        self.phone_rows = PhoneRows(self.phone, task_card, finished=False)
        self.file_task = add(vertical(16), label(translate("正在传输"), "section-title"), task_card)
        self.file_task.set_visible(False)
        self.file_message = label("", "soft", selectable=True)
        self.file_message.set_visible(False)

        self.file_search = Gtk.Entry(placeholder_text=translate("搜索文件名"), width_chars=16, max_width_chars=18)
        name_widget(self.file_search, translate("搜索文件名"))
        self.file_search.connect("changed", lambda *_: self.render_file_history())
        heading = add(hbox(), label(translate("最近的文件"), "section-title", hexpand=True), self.file_search)
        self.file_history = vertical(0, "card")
        add(page, self.receipt_notice, self.file_cards, self.file_empty, self.file_task, self.file_message,
            heading, self.file_history)
        self.render_file_cards()
        self.render_file_history()
        self.load_file_history()

    def poll_files(self):
        if self.closed:
            return False
        self.peer_command({"op": "state"})
        if self.pages.get_visible_child_name() == "files":
            self.load_file_history()
        return True

    def peer_command(self, command):
        polling = command.get("op") == "state"
        if polling and self.peer_polling:
            return
        if polling:
            self.peer_polling = True

        def work():
            state = {}
            try:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client_socket:
                    client_socket.settimeout(0.8)
                    client_socket.connect(str(self.client.HOME / "desktop-peer.sock"))
                    client_socket.sendall(json.dumps(command).encode() + b"\n")
                    with client_socket.makefile("rb") as stream:
                        state = json.loads(stream.readline(65536))
            except (OSError, ValueError):
                pass
            GLib.idle_add(done, state)

        def done(state):
            if polling:
                self.peer_polling = False
            if self.closed:
                return False
            if state or polling:
                self.display_peers(state)
            elif command.get("op") == "openLink":
                if command.get("id") == self.file_link_id:
                    self.file_link_result = "unavailable"
                    self.show_link_status(translate("目标设备不可用"))
            else:
                self.show_file_message(translate("文件服务暂时不可用，请确认共享仍在运行。"))
            return False

        threading.Thread(target=work, daemon=True).start()

    def display_peers(self, state):
        devices = state.get("devices", {})
        local = state.get("self", "")
        if devices != self.file_devices or local != self.file_self:
            self.file_devices = devices
            self.file_self = local
            self.render_file_cards()
        self.file_empty.set_text(translate("还没有连接可以传文件的电脑。" if local and local != "connecting" else
                                          "开始共享或连接主控后，其他电脑也会显示在这里。"))
        self.learn_controller(state)
        if state:
            self.render_file_receipt(state.get("fileReceipt", {}))
        transfer = state.get("transfer", {})
        stage = transfer.get("stage")
        inbound = transfer.get("direction") == "in"
        # An incoming request is answered in the notice above.
        self.peer_row.set_visible(bool(transfer) and not (inbound and stage == "waiting"))
        if transfer:
            direction = fill("来自 %1" if inbound else "发到 %1", transfer["peer"])
            sent, total = transfer.get("bytes", 0), transfer.get("total", 0)
            self.peer_row.set_file(
                transfer["name"], fill("%1，%2", direction, translate(state.get("status", ""))) if stage == "waiting" else
                fill("%1，%2，共 %3", direction, file_size_label(sent), file_size_label(total)))
            self.peer_row.set_progress(stage != "waiting", *((sent, total) if total else (stage == "verifying", 1)))
        self.refresh_tasks()
        if state:
            status = "" if transfer else state.get("status", "")
            # What happened before this window opened is in the list already.
            if self.file_last_status is not None and status != self.file_last_status and not self.file_packing:
                self.show_file_message(translate(status))
            self.file_last_status = status
        link = state.get("linkResult", {})
        if link.get("id") and link["id"] == self.file_link_id and link.get("result") != self.file_link_result:
            self.file_link_result = link.get("result", "")
            self.show_link_status({
                "opened": fill("已请求在 %1 打开浏览器", self.file_link_target),
                "refused": translate("对方拒绝打开链接"),
                "timeout": translate("等待目标设备响应超时"),
                "waiting": fill("等待 %1 响应", self.file_link_target),
            }.get(self.file_link_result, translate("目标设备未能打开链接")))
        return False

    def render_file_receipt(self, receipt):
        waiting = receipt if receipt.get("stage") == "waiting" else {}
        if waiting == self.file_receipt:
            return
        arrived = bool(waiting) and waiting.get("key") != self.file_receipt.get("key")
        self.file_receipt = waiting
        self.receipt_notice.set_visible(bool(waiting))
        self.file_badge.set_text("1" if waiting else "")
        self.file_badge.set_visible(bool(waiting))
        if not waiting:
            return
        names = [member["name"] for member in waiting.get("members", [])]
        self.receipt_title.set_text(fill("%1 想发送 %2 个文件", waiting["peer"], len(names)) if len(names) > 1 else
                                    fill("%1 想发送「%2」", waiting["peer"], waiting["name"]))
        self.receipt_title.set_tooltip_text("\n".join(names) or None)
        folder = Path(waiting["directory"]) if waiting.get("directory") else self.file_receive_folder()
        self.receipt_details.set_text(fill("%1，保存到「%2」", file_size_label(waiting["total"]), self.folder_label(folder)))
        # The sender waits for an answer, so show the question.
        if arrived and self.pages.get_visible_child_name() != "files":
            self.select_page("files")

    def answer_file(self, decision):
        self.peer_command({"op": "respondFile", "id": self.file_receipt.get("id"), "action": decision})

    def availability(self, row):
        if row.get("offline"):
            return "离线"
        if not row.get("caps", 0) & 4:
            return "在线，未允许接收文件"
        return {"confirm": "在线，由对方确认", "direct": "在线，直接保存",
                "autoOpen": "在线，收到后自动打开"}.get(row.get("fileMode"), "在线，可以接收文件")

    def make_phone_card(self):
        self.phone_type = label("", "soft", wrap=False)
        self.phone_dot = dot()
        self.phone_state = label("")
        self.phone_show = button(translate("显示二维码"))
        self.phone_show.connect("clicked", lambda *_: self.show_phone_code())
        self.phone_choose = self.file_chooser(PHONE)
        self.phone_leave = name_widget(button(translate("断开"), "text-link"), translate("断开手机"))
        self.phone_leave.connect("clicked", lambda *_: self.phone.disconnect())
        actions = add(hbox(6), self.phone_show, self.phone_choose, self.phone_leave)
        actions.set_margin_top(10)
        box = add(vertical(1, "file-card"), add(hbox(5), label(translate("手机"), "item-title", wrap=False), self.phone_type),
                  add(hbox(7), self.phone_dot, self.phone_state), actions)
        self.accept_drops(box, PHONE)
        return box

    # The phone session asks its owner for these

    def phone_options(self):
        network = self.ui.get("phoneNetwork")
        return {"encrypted": self.ui.get("encryptPhone") is True, "computer": self.screen_name(),
                "network": network if isinstance(network, str) else ""}

    def phone_changed(self):
        if self.closed:
            return
        phone = self.phone
        ending = phone.ending() if phone.state == product_phone.ENDED else None
        moving = phone.running()
        self.phone_type.set_text(phone.phone if phone.linked else translate("iPhone 或安卓"))
        self.phone_state.set_text(
            ending.title if ending else translate("未连接，扫码就能互传文件") if not phone.linked else
            translate("手机不在网页上") if phone.away else
            fill("已连接，正在传输 %1 个文件", moving) if moving else translate("已连接"))
        set_tone(self.phone_dot, "live" if phone.linked and not phone.away else "warn" if ending and ending.problem else "")
        # The same buttons while the phone is away. Another one would move every card whenever the phone leaves the page.
        self.phone_show.set_visible(not phone.linked)
        self.phone_choose.set_visible(phone.linked)
        self.phone_leave.set_visible(phone.linked)
        self.arrange_file_cards()
        self.refresh_tasks()
        if self.phone_dialog:
            self.phone_dialog.refresh()

    def phone_notice(self, text):
        self.tell(PHONE, text)

    def show_phone_code(self):
        if self.phone.linked:
            return
        if self.phone_dialog:
            self.phone_dialog.close()
        self.phone.begin()
        self.phone_dialog = PhoneDialog(self)
        self.phone_dialog.present()

    def refresh_tasks(self):
        self.phone_rows.refresh()
        self.file_task.set_visible(self.peer_row.get_visible() or bool(self.phone_rows.rows))

    def file_chooser(self, peer, name=""):
        """The GTK picker takes either files or a folder, so the button offers both."""
        choose = Gtk.MenuButton(label=translate("选择文件"), valign=Gtk.Align.CENTER)
        name_widget(choose, translate("选文件发给手机") if peer == PHONE else fill("选文件发送给 %1", name))
        choices = vertical(2)
        popover = Gtk.Popover(child=choices, has_arrow=False)
        for text, folder in (("选择文件…", False), ("选择文件夹…", True)):
            item = Gtk.Button(child=label(translate(text), wrap=False))
            item.connect("clicked", lambda _item, pick=folder: (popover.popdown(), self.choose_file(peer, pick)))
            choices.append(item)
        choose.set_popover(popover)
        return choose

    def render_file_cards(self):
        for box in self.file_cards_list:
            self.file_cards.remove(box.get_parent())
        self.file_links.clear()
        self.file_states.clear()
        self.file_cards_list = []
        order = sorted(self.file_devices.items(), key=lambda item: (bool(item[1].get("offline")), item[1].get("name", "")))
        for peer, row in order:
            caps = row.get("caps", 0)
            if peer == self.file_self or not caps & 8:
                continue
            name = row.get("name", "")
            can_receive = bool(caps & 4) and not row.get("offline", False)
            title = label(name, "item-title", wrap=False, ellipsize=Pango.EllipsizeMode.END)
            title.set_tooltip_text(name)
            mark = dot()
            set_tone(mark, "" if row.get("offline") else "live" if can_receive else "warn")
            state = label(translate(self.availability(row)))
            choose = self.file_chooser(peer, name)
            choose.set_sensitive(can_receive)
            link = button(translate("打开剪贴板里的链接"), "text-link")
            name_widget(link, fill("在 %1 打开链接", name))
            link.connect("clicked", lambda _button, target=peer: self.refresh_file_clipboard(target))
            self.file_links[peer] = link
            self.file_states[peer] = state
            actions = add(hbox(6), choose, link)
            actions.set_margin_top(10)
            # A device that can take files now has a solid outline; one that is offline or not allowed, a dashed one.
            box = add(vertical(1, "file-card"), add(hbox(5), title, label(row.get("os", ""), "soft", wrap=False)),
                      add(hbox(7), mark, state), actions)
            if can_receive:
                self.accept_drops(box, peer)
            else:
                box.add_css_class("unavailable")
            self.file_cards.insert(box, len(self.file_cards_list))
            self.file_cards_list.append(box)
        self.file_empty.set_visible(not self.file_links)
        self.arrange_file_cards()
        self.update_link_buttons()

    def accept_drops(self, box, peer):
        formats = Gdk.ContentFormatsBuilder.new()
        formats.add_mime_type("text/uri-list")
        formats.add_gtype(Gdk.FileList.__gtype__)
        target = Gtk.DropTargetAsync.new(formats.to_formats(), Gdk.DragAction.COPY)

        def entered(*_args):
            box.add_css_class("drop-ready")
            return Gdk.DragAction.COPY

        def dropped(*args):
            box.remove_css_class("drop-ready")
            return self.drop_file(*args, peer)

        target.connect("drag-enter", entered)
        target.connect("drag-leave", lambda *_: box.remove_css_class("drop-ready"))
        target.connect("drop", dropped)
        box.add_controller(target)

    def arrange_file_cards(self):
        """Up to three cards a row share the width, none wider than the limit."""
        if not self.width:
            return
        cards = [*self.file_cards_list, self.phone_card]
        for box in cards:
            box.set_size_request(-1, -1)
        smallest = max(CARD_WIDTH[0], *(box.measure(Gtk.Orientation.HORIZONTAL, -1)[0] for box in cards))
        available = self.width - (54 if self.narrow else 172) - 41
        columns = max(1, min(3, (available + 12) // (smallest + 12)))
        width = max(smallest, min((available - (columns - 1) * 12) // columns, max(smallest, CARD_WIDTH[1])))
        for box in cards:
            box.set_size_request(width, -1)

    def update_link_buttons(self):
        for peer, control in self.file_links.items():
            row = self.file_devices.get(peer, {})
            control.set_sensitive(bool(self.clip_text and row.get("links") and self.file_link_result != "waiting"))
            control.set_tooltip_text(self.clip_text or translate("先在这台电脑上复制一个网页链接。"))

    @staticmethod
    def clipboard_website(value):
        text = (value or "").strip()
        if len(text) > 4096 or not re.match(r"https?://", text, re.IGNORECASE) or re.search(r"[\s\\\x00-\x1f\x7f]", text):
            return ""
        try:
            scheme, authority, *_ = urlsplit(text)
            return text if scheme in ("http", "https") and authority and "@" not in authority else ""
        except ValueError:
            return ""

    def show_link_status(self, text):
        """Opening a link has no page of its own, so the answer appears on the card that was used."""
        if state := self.file_states.get(self.file_link_peer):
            state.set_text(text)
        self.update_link_buttons()
        if self.file_link_result != "waiting":
            GLib.timeout_add(4500, self.reset_link_feedback, self.file_link_id)

    def reset_link_feedback(self, request):
        if not self.closed and request == self.file_link_id:
            self.file_link_id = self.file_link_result = ""
            if state := self.file_states.get(self.file_link_peer):
                state.set_text(translate(self.availability(self.file_devices.get(self.file_link_peer, {}))))
            self.update_link_buttons()
        return False

    def refresh_file_clipboard(self, peer=None):
        if self.closed or self.pages.get_visible_child_name() != "files":
            return
        self.clip_serial += 1
        serial, previous = self.clip_serial, self.clip_text

        def received(clipboard, response):
            if self.closed or serial != self.clip_serial or self.pages.get_visible_child_name() != "files":
                return
            try:
                current = self.clipboard_website(clipboard.read_text_finish(response))
            except GLib.Error:
                current = ""
            self.clip_text = current
            if peer and current and current == previous and self.file_devices.get(peer, {}).get("links"):
                self.file_link_id = GLib.uuid_string_random()
                self.file_link_result = "waiting"
                self.file_link_peer = peer
                self.file_link_target = self.file_devices[peer]["name"]
                self.show_link_status(fill("等待 %1 响应", self.file_link_target))
                self.peer_command({"op": "openLink", "id": self.file_link_id, "to": peer, "url": current})
            self.update_link_buttons()

        self.clipboard.read_text_async(None, received)

    def send_files(self, files, peer):
        if peer != PHONE and not self.file_devices.get(peer, {}).get("caps", 0) & 4:
            self.show_file_message(translate("目标设备已离线或未允许接收文件。"))
            return False
        paths = [item.get_path() for item in files if item.is_native()]
        if not paths or len(paths) != len(files) or any(not path for path in paths):
            self.tell(peer, translate("请选择本地普通文件。"))
            return False
        if self.file_packing:
            self.tell(peer, translate("正在压缩上一个文件夹，请稍候。"))
            return True
        # Files dropped before a phone is connected open the QR code, which says what will be waiting.
        if peer == PHONE and not self.phone.linked and not self.phone_dialog:
            self.show_phone_code()
        folders = [path for path in paths if Path(path).is_dir() and not Path(path).is_symlink()]
        if folders:
            self.pack_and_send(paths, folders, peer)
            return True
        return self.send_paths(paths, peer)

    def tell(self, peer, text, seconds=8):
        """The QR window covers this page, so it repeats what concerns the phone."""
        self.show_file_message(text, seconds)
        if peer == PHONE and self.phone_dialog:
            self.phone_dialog.show_note(text, seconds)

    def show_file_message(self, text, seconds=8):
        """Results stay for a moment; the file list keeps the lasting record."""
        if self.file_message_timer:
            GLib.source_remove(self.file_message_timer)
            self.file_message_timer = 0
        self.file_message.set_text(text)
        self.file_message.set_visible(bool(text))

        def hide():
            self.file_message_timer = 0
            self.file_message.set_visible(False)
            return False

        if text and seconds:
            self.file_message_timer = GLib.timeout_add_seconds(seconds, hide)

    def send_paths(self, paths, peer):
        if peer == PHONE:
            # The service answers for each file, so one that cannot be sent does not hold up the others.
            sent = self.phone.add(paths)
            if not sent:
                self.tell(peer, translate("连接已经结束，文件没有发送。"))
            return sent
        refusal = self.client.unsendable(paths)
        if refusal:
            message, (name, *sizes) = refusal
            self.show_file_message(fill(message, name, *map(file_size_label, sizes)))
            return False
        self.peer_command({"op": "send", "to": peer, "path": paths[0], "paths": paths})
        return True

    def pack_and_send(self, paths, folders, peer):
        """Folders go as one .zip each, made off the main thread; the archives wait in outgoing for two days."""
        self.file_packing = True
        phone_round = self.phone.round
        self.tell(peer, fill("正在压缩「%1」…", product_phone.readable(Path(folders[0]).name)), seconds=0)

        def work():
            made, failed = {}, None
            for folder in folders:
                try:
                    made[folder] = str(self.client.pack_folder(folder))
                except OSError:
                    failed = product_phone.readable(Path(folder).name)
                    break
            GLib.idle_add(finished, made, failed)

        def finished(made, failed):
            self.file_packing = False
            if self.closed:
                return False
            self.tell(peer, "")
            # The phone may have left in the meantime, and another one may have come.
            ended = peer == PHONE and self.phone.round != phone_round
            if failed:
                self.tell(peer, fill("「%1」压缩失败，没有发送。", failed))
            elif ended:
                self.tell(peer, translate("连接已经结束，文件没有发送。"))
            if failed or ended or not self.send_paths([made.get(path, path) for path in paths], peer):
                for archive in made.values():
                    shutil.rmtree(Path(archive).parent, ignore_errors=True)
            return False

        threading.Thread(target=work, name="deskskim-pack", daemon=True).start()

    def choose_file(self, peer, folder=False):
        title = translate("选择要发送的文件夹" if folder else "选择要发送的文件")
        action = Gtk.FileChooserAction.SELECT_FOLDER if folder else Gtk.FileChooserAction.OPEN
        parent = self.phone_dialog.window if peer == PHONE and self.phone_dialog else self.window
        chooser = Gtk.FileChooserNative.new(title, parent, action, translate("发送文件"), translate("取消"))
        chooser.set_select_multiple(not folder)
        # A picker can stay open for long, and what was meant for one phone must not reach the next one.
        phone_round = self.phone.round

        def done(dialog, response):
            files = dialog.get_files() if response == Gtk.ResponseType.ACCEPT else None
            dialog.destroy()
            if self.closed or not files:
                return
            if peer == PHONE and not (self.phone.active and self.phone.round == phone_round):
                self.tell(peer, translate("连接已经结束，文件没有发送。"))
            else:
                self.send_files([files.get_item(i) for i in range(files.get_n_items())], peer)

        chooser.connect("response", done)
        self.picker = chooser
        chooser.show()

    def drop_file(self, _target, drop, _x, _y, peer):
        phone_round, linked = self.phone.round, self.phone.linked
        limit = PHONE_DROP_LIMIT if peer == PHONE else DROP_LIMIT

        def finish(files):
            # Reading the names takes a moment, in which the phone can leave.
            ended = peer == PHONE and (self.phone.round != phone_round or linked and not self.phone.linked)
            if ended and not self.closed:
                self.tell(peer, translate("连接已经结束，文件没有发送。"))
            accepted = not self.closed and not ended and self.send_files(files, peer)
            drop.finish(Gdk.DragAction.COPY if accepted else Gdk.DragAction(0))

        def read_file_list(source, result):
            try:
                value = source.read_value_finish(result)
                if isinstance(value, GObject.Value):
                    value = value.get_value()
                files = value.get_files() if value is not None else []
            except GLib.Error:
                files = []
            finish(files)

        def read_uri_list(source, result):
            try:
                stream, _ = source.read_finish(result)
                if stream is None:
                    finish([])
                    return
            except GLib.Error:
                finish([])
                return
            contents = bytearray()
            def read_chunk(reader, result):
                try:
                    chunk = reader.read_bytes_finish(result).get_data()
                    contents.extend(chunk)
                    if chunk and len(contents) < limit:
                        reader.read_bytes_async(DROP_LIMIT, GLib.PRIORITY_DEFAULT, None, read_chunk)
                        return
                    uris = GLib.uri_list_extract_uris(contents.decode("utf-8")) if not chunk else []
                except (GLib.Error, UnicodeError):
                    uris = []
                finish([Gio.File.new_for_uri(uri) for uri in uris])
            stream.read_bytes_async(4096, GLib.PRIORITY_DEFAULT, None, read_chunk)

        if drop.get_formats().contain_mime_type("text/uri-list"):
            drop.read_async(["text/uri-list"], GLib.PRIORITY_DEFAULT, None, read_uri_list)
        else:
            drop.read_value_async(Gdk.FileList.__gtype__, GLib.PRIORITY_DEFAULT, None, read_file_list)
        return True

    def file_policy(self):
        try:
            raw = (self.file_config / "settings.json").read_bytes()
            value = json.loads(raw) if len(raw) <= 65536 else {}
            return value if isinstance(value, dict) else {}
        except (OSError, ValueError):
            return {}

    def save_file_policy(self, **changes):
        try:
            self.client.write_private(self.file_config / "settings.json",
                                      json.dumps({**self.file_policy(), **changes}).encode())
            return True
        except OSError:
            self.notify("无法保存接收设置。")
            return False

    def receive_mode(self):
        policy = self.file_policy()
        if not policy.get("receiveFiles", self.options["files"]):
            return "none"
        if not policy.get("directReceive", False):
            return "ask"
        return "open" if policy.get("autoOpen", False) else "save"

    def file_receive_folder(self, policy=None):
        policy = self.file_policy() if policy is None else policy
        directory = policy.get("directory", "")
        if directory and Path(directory).is_absolute() and not directory.startswith("//"):
            return Path(directory)
        downloads = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DOWNLOAD)
        return (Path(downloads) if downloads else Path.home() / "Downloads") / "DeskSkim"

    @staticmethod
    def folder_label(folder):
        downloads = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DOWNLOAD) or Path.home() / "Downloads"
        try:
            inside = Path(folder).relative_to(downloads)
        except ValueError:
            return str(folder)
        return fill("下载 / %1", " / ".join(inside.parts)) if inside.parts else str(folder)

    def open_file_folder(self):
        folder = self.file_receive_folder()
        try:
            folder.mkdir(parents=True, exist_ok=True)
            Gio.AppInfo.launch_default_for_uri(folder.as_uri(), None)
        except (OSError, GLib.Error):
            self.show_file_message(translate("无法打开接收文件夹。"))

    def load_file_history(self):
        folder = self.file_config / "history"
        try:
            entries = sorted(folder.glob("*.json"))
            stamp = [(path, path.stat().st_mtime_ns) for path in entries]
        except OSError:
            return
        if stamp == self.file_history_stamp:
            return
        self.file_history_stamp = stamp
        self.file_records = []
        for path in entries:
            try:
                with path.open("rb") as stream:
                    row = json.loads(stream.read(65536))
                if isinstance(row, dict) and isinstance(row.get("time"), int):
                    self.file_records.append(row)
            except (OSError, ValueError):
                continue
        self.file_records.sort(key=lambda item: item["time"], reverse=True)
        self.render_file_history()

    def render_file_history(self):
        empty(self.file_history)
        search = self.file_search.get_text().strip().casefold()
        today = date.today()
        for row in self.file_records:
            name = row.get("name", "")
            if search not in name.casefold():
                continue
            try:
                stamp = datetime.fromtimestamp(row["time"] / 1000)
            except (ValueError, OverflowError, OSError):
                continue
            when = f"{stamp:%H:%M}" if stamp.date() == today else \
                translate("昨天") if stamp.date() == today - timedelta(days=1) else f"{stamp:%m-%d}"
            inbound = row.get("direction") == "in"
            path = row.get("path", "")
            origin = fill("来自 %1" if inbound else "发到 %1", row.get("peer", ""))
            entry = line(self.file_history, name, fill("%1，%2，%3", origin, file_size_label(row.get("total")), when))
            entry.title.set_tooltip_text(path or name)
            entry.detail.set_tooltip_text(f"{stamp:%Y-%m-%d %H:%M:%S}")
            if inbound and path and Path(path).is_file():
                opened = name_widget(button(translate("打开")), fill("打开 %1", name))
                reveal = button(translate("在文件夹中显示"), "text-link")
                opened.connect("clicked", lambda _button, file=Path(path): self.open_file_uri(file.as_uri()))
                reveal.connect("clicked", lambda _button, file=Path(path): self.open_file_uri(file.parent.as_uri()))
                add(entry, opened, reveal)
            else:
                entry.append(label(translate("文件已移动或删除" if inbound and path else row.get("status", "")),
                                   "soft", wrap=False))
        if not self.file_history.get_first_child():
            self.file_history.append(add(hbox(0, "line"), label(
                translate("没有匹配的文件。" if self.file_records else "还没有收发过文件。"), "soft")))

    def open_file_uri(self, uri):
        try:
            Gio.AppInfo.launch_default_for_uri(uri, None)
        except GLib.Error:
            self.show_file_message(translate("无法打开文件或文件夹。"))

    # Settings

    def setting_switch(self, parent, title, description, active, changed):
        """A switch that takes effect at once."""
        control = Gtk.Switch(active=active)
        row = line(parent, translate(title), translate(description), control)
        row.control = control
        control.connect("notify::active", lambda *_: self.syncing or changed(control.get_active()))
        return row

    def sync(self, control, value):
        """Show a value without treating it as the user's choice."""
        self.syncing = True
        try:
            if isinstance(control, Gtk.DropDown):
                control.set_selected(value)
            else:
                control.set_active(value)
        finally:
            self.syncing = False

    def unit_enabled(self, unit):
        return state_result(self.client, "is-enabled", unit) == "enabled"

    def build_general(self, page):
        startup = card(page)
        self.startup = {}
        for title, description, unit in (
            ("登录后自动打开", "", self.client.PRODUCT_GUI_SERVICE),
            ("登录后自动连接主控", "不打开窗口也会连接。", self.client.SERVICE),
        ):
            def changed(enabled, unit=unit):
                self.background(lambda: self.client.call_user("enable" if enabled else "disable", unit, check=True),
                                lambda: self.sync(self.startup[unit].control, self.unit_enabled(unit)))

            self.startup[unit] = self.setting_switch(startup, title, description, self.unit_enabled(unit), changed)
        self.close_choice = Choice(((True, translate("留在托盘")), (False, translate("退出"))),
                                   self.ui.get("closeToTray", True), lambda value: self.save_ui(closeToTray=value))
        line(startup, translate("关闭窗口时"), "", self.close_choice)

        interface = card(page)
        self.language = Gtk.DropDown.new_from_strings([translate("跟随系统"), "简体中文", "English"])
        choices = ("system", "zh", "en")
        self.language.set_selected(choices.index(self.choice) if self.choice in choices else 0)

        def switch_language(control, _property):
            self.client.write_private(self.client.HOME / "language", choices[control.get_selected()].encode())
            self.rebuild()

        self.language.connect("notify::selected", switch_language)
        line(interface, translate("界面语言"), "", self.language)

        def change_appearance(value):
            self.save_ui(appearance=value)
            theme.apply(value)

        self.appearance = Choice((("", translate("跟随系统")), ("light", translate("浅色")), ("dark", translate("深色"))),
                                 theme.appearance, change_appearance)
        line(interface, translate("外观"), "", self.appearance)
        self.build_shortcut(interface)

        version = label(f"DeskSkim {self.client.PRODUCT_VERSION}", "soft", selectable=True, hexpand=True)
        home = button(translate("项目主页"), "text-link")
        home.connect("clicked", lambda *_: self.open_file_uri(PROJECT))
        about = button(translate("关于 DeskSkim"), "text-link")
        about.connect("clicked", lambda *_: self.show_about())
        page.append(add(hbox(2), version, home, about))

    def show_about(self):
        sheet = Sheet(self.window, translate("关于 DeskSkim"), f"DeskSkim {self.client.PRODUCT_VERSION}")
        add(sheet.body, label(translate("跨设备键鼠共享与文件传输")),
            label(translate("DeskSkim 基于 Deskflow 开源项目。") + translate("完整开源许可文本随安装包提供。"), "soft"))
        sheet.answer(translate("关闭"), "primary")
        return sheet.present()

    def build_shortcut(self, parent):
        self.shortcut_keys = hbox(4)
        self.shortcut_prompt = label("", "recorder", wrap=False)
        self.shortcut_edit = button(translate("更改"))
        self.shortcut_row = line(parent, translate("打开文件窗口"), translate("在任何应用里打开「文件」。"))
        name_widget(self.shortcut_edit, fill("更改%1快捷键", translate("打开文件窗口")))
        add(self.shortcut_row, self.shortcut_keys, self.shortcut_prompt, self.shortcut_edit)
        self.shortcut_edit.connect("clicked", lambda *_: self.set_recording(not self.recording))
        self.set_recording(False)

    def shortcut(self):
        return getattr(self.window.get_application(), "deskskim_shortcut", None)

    def set_recording(self, recording):
        self.recording = recording
        shortcut = self.shortcut()
        accel = shortcut.accel if shortcut else DEFAULT_SHORTCUT
        empty(self.shortcut_keys)
        valid, key, mods = Gtk.accelerator_parse(accel) if accel else (False, 0, 0)
        for part in Gtk.accelerator_get_label(key, mods).split("+") if valid else [translate("未设置")]:
            self.shortcut_keys.append(label(part, "keycap" if valid else "soft", wrap=False, valign=Gtk.Align.CENTER))
        self.shortcut_keys.set_visible(not recording)
        self.shortcut_prompt.set_text(translate("按下新的组合键，退格清除，Esc 取消"))
        self.shortcut_prompt.set_visible(recording)
        self.shortcut_edit.set_label(translate("取消" if recording else "更改"))
        self.describe_shortcut("")

    def describe_shortcut(self, problem):
        describe(self.shortcut_row, translate(problem or "在任何应用里打开「文件」。"))
        set_tone(self.shortcut_row.detail, "warn" if problem else "")

    def record_shortcut(self, _controller, key, _code, mods):
        """Keys are recorded in the line itself. Another page or Esc ends it."""
        if not self.recording:
            return False
        mods &= Gtk.accelerator_get_default_mod_mask()
        if key == Gdk.KEY_Escape and not mods:
            self.set_recording(False)
            return True
        if key in (Gdk.KEY_Tab, Gdk.KEY_ISO_Left_Tab) and not mods & ~Gdk.ModifierType.SHIFT_MASK:
            return False
        if Gdk.keyval_name(key).rpartition("_")[0] in ("Control", "Alt", "Shift", "Super", "Meta", "ISO_Level3"):
            return True
        accel = "" if key in (Gdk.KEY_BackSpace, Gdk.KEY_Delete) and not mods else \
            Gtk.accelerator_name(Gdk.keyval_to_lower(key), mods)
        if accel and not ordinary_key(key):
            self.describe_shortcut("这里不支持符号键和小键盘，请换一个键。")
            return True
        try:
            if accel:
                WindowShortcut.chord(accel)
            if shortcut := self.shortcut():
                shortcut.save(accel)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            self.describe_shortcut(str(error))
            return True
        self.set_recording(False)
        return True

    def save_options(self, **changed):
        """Takes effect when the connection starts; the bar at the bottom offers to reconnect."""
        options = self.client.receive_options({**self.options, **changed})
        try:
            self.client.write_private(self.client.HOME / "permissions.json", json.dumps(options).encode())
        except OSError as error:
            self.notify(str(error))
        else:
            self.options = options
            self.client.activity("permissions", self.peer.get("host", ""))
        self.refresh_permissions()
        self.refresh_connection()

    def build_permissions(self, page):
        self.permissions = {}

        def permission(parent, key, title, description=""):
            self.permissions[key] = self.setting_switch(parent, title, description, self.options[key],
                                                        lambda allowed: self.save_options(**{key: allowed}))

        clipboard = card(page)
        permission(clipboard, "clipboard", "同步剪贴板", "文字和图片。")
        permission(clipboard, "capture", "区域截图", "允许主控在本机打开选区，截图进入本机剪贴板。")

        incoming = card(page)
        self.receive_modes = ("none", "ask", "save", "open")
        self.receive_files = Gtk.DropDown.new_from_strings(
            [translate(text) for text in ("不接收", "每次询问", "直接保存", "保存并打开")])
        self.receive_row = line(incoming, translate("接收文件"), " ", self.receive_files)
        self.receive_folder = button(translate("更改文件夹…"), "text-link", "inline")
        self.receive_folder.set_halign(Gtk.Align.START)
        self.receive_folder.set_margin_top(4)
        self.receive_folder.connect("clicked", lambda *_: self.choose_receive_folder())
        self.receive_row.words.append(self.receive_folder)
        self.receive_files.connect("notify::selected", lambda *_: self.syncing or self.save_receive_mode())
        # Counts from the next QR code, so a connected phone is not cut off.
        self.encrypt_phone = self.setting_switch(
            incoming, "加密手机传输", "手机连接时会先提示不安全，需要手动继续。", self.ui.get("encryptPhone") is True,
            lambda encrypted: self.save_ui(encryptPhone=encrypted))
        self.receive_links = self.setting_switch(
            incoming, "打开对方发来的网页链接", "用本机默认浏览器打开。", False, self.save_receive_links)

        actions = card(page)
        permission(actions, "lock", "锁定这台电脑")
        permission(actions, "ime", "切换输入法", "使用本机 Fcitx5 切换输入模式。")
        helper = os.access(Path.home() / ".local/bin/doubao-dictate", os.X_OK)
        permission(actions, "voice", "触发听写", "主控按住右 Ctrl 时，在这台电脑上按下听写键。")
        if not helper:
            row = self.permissions["voice"]
            describe(row, row.detail.get_text() + translate("还没有找到听写助手（~/.local/bin/doubao-dictate）。"))
        self.refresh_permissions()

    def refresh_permissions(self):
        for key, row in self.permissions.items():
            self.sync(row.control, self.options[key])
        self.permissions["capture"].set_visible(self.options["clipboard"])
        mode = self.receive_mode()
        self.sync(self.receive_files, self.receive_modes.index(mode))
        self.receive_folder.set_visible(mode != "none")
        describe(self.receive_row, fill("保存到「%1」。", self.folder_label(self.file_receive_folder())))
        self.sync(self.receive_links.control, self.file_policy().get("receiveLinks") is True)

    def save_receive_mode(self):
        mode = self.receive_modes[self.receive_files.get_selected()]
        changes = {"receiveFiles": mode != "none"}
        if mode != "none":
            changes.update(directReceive=mode != "ask", autoOpen=mode == "open")
        # The file service reads its policy for every request, so this needs no new connection.
        if self.save_file_policy(**changes):
            self.save_options(files=mode != "none")
        else:
            self.refresh_permissions()

    def save_receive_links(self, allowed):
        if self.save_file_policy(receiveLinks=allowed):
            self.client.activity("permissions", self.peer.get("host", ""))
        self.refresh_permissions()
        self.refresh_connection()

    def choose_receive_folder(self):
        chooser = Gtk.FileChooserNative.new(translate("选择接收目录"), self.window, Gtk.FileChooserAction.SELECT_FOLDER,
                                            translate("选择"), translate("取消"))

        def done(picker, response):
            path = picker.get_file().get_path() if response == Gtk.ResponseType.ACCEPT else None
            picker.destroy()
            if path and self.save_file_policy(directory=path):
                self.refresh_permissions()

        chooser.connect("response", done)
        self.folder_chooser = chooser
        chooser.show()

    def build_audio(self, page):
        box = card(page)
        self.audio_tools = all(shutil.which(tool) for tool in ("pw-cat", "pw-dump", "pw-loopback"))
        self.audio_values = []
        self.audio_labels = Gtk.StringList()
        self.audio_target = Gtk.DropDown(model=self.audio_labels)
        self.audio_row = line(box, translate("1. 虚拟麦克风"), " ", self.audio_target)
        self.audio_target.connect("notify::selected", lambda *_: self.syncing or self.save_audio())
        self.audio_app = line(box, translate("2. 在录音或听写软件里选它"), " ")
        self.sound_badge = SoundBadge(28)
        self.sound_state = label("", wrap=False)
        self.audio_check = line(box, translate("3. 检查声音"), translate("在主控那边说句话。"),
                                add(hbox(7), self.sound_badge, self.sound_state))
        # The receiver reads this file a few times a second, so a change is heard without reconnecting.
        adjustment = Gtk.Adjustment(value=self.client.audio_volume(), lower=0, upper=self.client.MAX_AUDIO_VOLUME,
                                    step_increment=5, page_increment=10)
        self.volume = Gtk.Scale(orientation=Gtk.Orientation.HORIZONTAL, adjustment=adjustment, draw_value=False,
                                valign=Gtk.Align.CENTER)
        self.volume.set_size_request(180, -1)
        self.volume_value = label(f"{self.client.audio_volume()}%", wrap=False, width_chars=5)
        self.volume_value.set_xalign(1)
        self.volume.connect("value-changed", self.change_volume)
        self.audio_volume = line(box, translate("接收音量"), translate("超过 100% 会放大声音，过响的部分自动压低。"),
                                 add(hbox(10), self.volume, self.volume_value))
        self.returning = self.setting_switch(card(page), "在主控播放这台电脑的声音", " ", self.options["return_audio"],
                                             lambda enabled: self.save_options(return_audio=enabled))
        self.show_audio_targets([])

    def returning_text(self):
        """(text, whether it needs the user) for the sound of this computer."""
        usual = "鼠标移到这台电脑，或主控对它开启 Sound Stick 时，声音改从主控播放，这台电脑的扬声器不响。", False
        # Only what the running connection was started with says something about the switch.
        if not self.options["return_audio"] or not self.connected or not (self.started_with or {}).get("return_audio"):
            return usual
        return {
            "standby": ("已就绪。鼠标移到这台电脑，或主控对它开启 Sound Stick 时，声音改从主控播放。", False),
            "playing": ("正在把声音送到主控，这台电脑的扬声器不响。听不到时，看主控的「设置 → 声音」。", False),
            "controller-too-old": ("主控的 DeskSkim 版本太旧，不能播放。更新主控的 DeskSkim，再重新连接。", True),
            "controller-cannot-play": ("主控的系统还不能播放。目前只有 Windows 主控支持。", True),
            "unsupported": ("需要 PipeWire。安装并启动 PipeWire 后重新连接主控。", True),
            "failed": ("没能播放。主控要用 Windows，DeskSkim 要更新到最新版，并在「设置 → 声音」里允许播放。也确认这台电脑的 WirePlumber 在运行，再重新连接。", True),
            "disconnected": ("声音的连接断开了。断开主控再重新连接就能恢复。", True),
        }.get(self.client.return_state(), usual)

    def refresh_returning(self):
        self.sync(self.returning.control, self.options["return_audio"])
        text, problem = self.returning_text()
        describe(self.returning, translate(text))
        set_tone(self.returning.detail, "warn" if problem else "")

    def change_volume(self, scale):
        value = self.client.set_audio_volume(round(scale.get_value()))
        self.volume_value.set_text(f"{value}%")

    def show_received_level(self):
        if self.closed:
            return False
        page = self.pages.get_visible_child_name() == "audio"
        if not page and not self.connected and not self.bar_sound.get_visible():
            return True
        level = self.client.received_level()
        self.bar_sound.set_visible(level >= 0)
        if level >= 0:
            self.bar_badge.set_level(level)
        if page:
            self.sound_badge.set_level(level)
            self.sound_state.set_text(translate("正在收到声音" if level >= 0 else "还没有收到声音"))
        return True

    def refresh_audio_targets(self):
        def work():
            found = self.client.audio_targets()
            GLib.idle_add(self.show_audio_targets, found)

        threading.Thread(target=work, daemon=True).start()

    def show_audio_targets(self, found):
        if self.closed:
            return
        values = [None, "", *found]
        labels = [translate("不接收"), MICROPHONE, *found]
        saved = self.options["audio_target"]
        if saved and saved not in found:
            values.append(saved)
            labels.append(saved + translate("（未找到）"))
        if values != self.audio_values:
            self.audio_values = values
            self.syncing = True
            self.audio_labels.splice(0, self.audio_labels.get_n_items(), labels)
            self.syncing = False
        self.refresh_audio()

    def refresh_audio(self):
        receiving, target = self.options["microphone"], self.options["audio_target"]
        self.sync(self.audio_target, self.audio_values.index(target) if receiving and target in self.audio_values else
                  1 if receiving else 0)
        describe(self.audio_row, translate(
            "需要 PipeWire 播放和虚拟设备工具。" if not self.audio_tools else
            "主控的麦克风声音不会送到这台电脑。" if not receiving else "主控的麦克风声音会送到这里，连接时自动创建。" if not target else
            "主控的麦克风声音会送到这里。"))
        describe(self.audio_app, fill("把那个软件的输入设备设为 %1。", MICROPHONE) if not target else
                 fill("把那个软件的输入设备设为 %1 配对的输入。", target))
        for row in (self.audio_app, self.audio_check, self.audio_volume):
            row.set_visible(receiving)
        self.refresh_returning()

    def save_audio(self):
        selected = self.audio_target.get_selected()
        if selected >= len(self.audio_values):
            return
        target = self.audio_values[selected]
        self.save_options(microphone=target is not None, audio_target=target or "")
        self.refresh_audio()

    # Diagnostics

    def environment_checks(self):
        problem = self.client.issue(os.environ)
        return (
            ("图形会话和输入", translate(str(problem)) if problem else translate("Wayland 与受限 uinput 可用。")),
            ("区域截图依赖", translate("已找到 slurp 和 grim。" if all(shutil.which(x) for x in ("slurp", "grim"))
                               else "需要安装 slurp 和 grim。")),
            ("虚拟麦克风依赖", translate("已找到 PipeWire 工具。" if self.audio_tools else "需要 PipeWire 播放和虚拟设备工具。")),
        )

    def build_diagnostics(self, page):
        self.shown_events = None
        self.events = vertical()
        self.events_scroll = Gtk.ScrolledWindow(child=self.events, propagate_natural_height=True,
                                                max_content_height=EVENT_HEIGHT * VISIBLE_EVENTS)
        self.events_scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        box = card(page)
        box.append(self.events_scroll)
        box.set_overflow(Gtk.Overflow.HIDDEN)
        export = button(translate("预览并导出"))
        export.connect("clicked", lambda *_: self.export_events())
        line(card(page), translate("导出诊断包"),
             translate("包含事件、版本和连接状态。设备名会换成代号，导出前可以预览。"), export)
        checks = card(page)
        for title, detail in self.environment_checks():
            line(checks, translate(title), detail)

    def event_lines(self, redact=False):
        """(time, text) of the last two weeks, newest first."""
        kinds = {"connected": "%1 已连接", "disconnected": "%1 已断开", "audio-start": "正在接收来自 %1 的麦克风",
                 "audio-stop": "麦克风接收已停止", "paired": "已与 %1 配对", "revoked": "已撤销 %1 的配对",
                 "identity-changed": "%1 的身份已改变，没有连接",
                 "permissions": "权限已更新"}
        statuses = {"requested": "已请求", "opened": "已请求打开浏览器", "unavailable": "未授权或不可用",
                    "refused": "已拒绝", "timeout": "超时", "busy": "有操作正在进行", "failed": "失败"}
        cutoff = time.time() - 14 * 86400
        events = [(stamp, name, kinds[kind], []) for stamp, kind, name in self.client.activity() if kind in kinds]
        for folder in ("history", "activity"):
            for path in (self.file_config / folder).glob("*.json"):
                try:
                    if path.stat().st_mtime < cutoff:
                        continue
                    with path.open("rb") as stream:
                        row = json.loads(stream.read(65536))
                    if not isinstance(row, dict) or not isinstance(row.get("time"), int) or row["time"] / 1000 < cutoff:
                        continue
                    kind = "file" if folder == "history" else row.get("type")
                    if kind not in ("file", "link") or not all(isinstance(row.get(key), str)
                                                               for key in ("peer", "status", "direction")):
                        continue
                    incoming = row["direction"] == "in"
                    if kind == "file":
                        title = "从 %1 接收文件" if incoming else "向 %1 发送文件"
                    else:
                        title = "从 %1 接收打开链接请求" if incoming else "请求在 %1 打开链接"
                    name = row.get("name")
                    details = [name] if kind == "file" and isinstance(name, str) and name and not redact else []
                    events.append((row["time"] / 1000, row["peer"], title,
                                   details + [translate(statuses.get(row["status"], row["status"]))]))
                except (OSError, ValueError):
                    continue
        events.sort(key=lambda event: event[0])
        aliases = {}
        lines = []
        known = self.ui.get("knownHost", {})
        for stamp, name, title, details in events:
            if redact and name:
                aliases.setdefault(name, len(aliases) + 1)
                name = fill("设备 %1", aliases[name])
            elif name and name == known.get("address"):
                name = known.get("name") or name
            lines.append((stamp, " · ".join([fill(title, name or translate("未知设备")), *details])))
        return lines[::-1][:500]

    def render_events(self):
        lines = self.event_lines()
        if (date.today(), lines) == self.shown_events:
            return
        self.shown_events = (date.today(), lines)
        empty(self.events)
        dated = any(date.fromtimestamp(stamp) != date.today() for stamp, _text in lines)
        for stamp, text in lines:
            when = datetime.fromtimestamp(stamp)
            clock = label(f"{when:%H:%M:%S}" if when.date() == date.today() else f"{when:%m-%d %H:%M}", "soft", wrap=False)
            clock.set_size_request(103 if dated else 73, -1)
            clock.set_tooltip_text(f"{when:%Y-%m-%d %H:%M:%S}")
            words = label(text, wrap=False, hexpand=True, ellipsize=Pango.EllipsizeMode.END)
            words.set_tooltip_text(text)
            self.events.append(add(hbox(0, "event"), clock, words))
        if not lines:
            self.events.append(add(hbox(0, "line"), label(translate("还没有记录。"), "soft")))

    def diagnostic_text(self):
        state = "已连接" if self.connected else "正在连接" if self.running else "未连接"
        summary = [f"DeskSkim {self.client.PRODUCT_VERSION} · Omarchy", translate(state)]
        summary += [f"{translate(title)} · {detail}" for title, detail in self.environment_checks()]
        events = [f"{datetime.fromtimestamp(stamp):%Y-%m-%d %H:%M:%S}  {text}" for stamp, text in self.event_lines(redact=True)]
        return "\n".join([*summary, "", *events]) + "\n"

    def export_events(self):
        data = self.diagnostic_text()
        sheet = Sheet(self.window, translate("诊断摘要预览"), width=560)
        text = label(data, "log", selectable=True)
        text.set_valign(Gtk.Align.START)
        sheet.body.append(Gtk.ScrolledWindow(child=text, min_content_height=320, max_content_height=320))

        def save():
            chooser = Gtk.FileChooserNative.new(translate("保存日志"), self.window, Gtk.FileChooserAction.SAVE,
                                                translate("保存"), translate("取消"))
            chooser.set_current_name("DeskSkim-events.txt")

            def done(native, answer):
                if answer == Gtk.ResponseType.ACCEPT:
                    try:
                        if path := native.get_file().get_path():
                            self.client.write_private(Path(path), data.encode("utf-8"))
                    except OSError as error:
                        self.notify(str(error))
                native.destroy()

            chooser.connect("response", done)
            self.log_chooser = chooser
            chooser.show()

        sheet.answer(translate("取消"))
        sheet.answer(translate("保存"), "primary", action=save)
        return sheet.present()

    # Advanced

    def build_advanced(self, page):
        network = card(page)
        self.name_entry = Gtk.Entry(text=self.screen_name(), width_chars=16, max_width_chars=20)
        self.name_row = line(network, translate("本机屏幕名"), translate("使用主控布局中登记的屏幕名。"), self.name_entry)
        self.name_entry.connect("activate", lambda *_: self.save_name())
        focus = Gtk.EventControllerFocus()
        focus.connect("leave", lambda *_: self.save_name())
        self.name_entry.add_controller(focus)
        line(network, translate("端口"), translate("两端要一致。"), label(str(self.client.PRODUCT_PORT), wrap=False))

        reset = card(page)
        manage = button(translate("管理"))
        manage.connect("clicked", lambda *_: self.manage_pairing())
        line(reset, translate("已配对的设备"), translate("查看配对码，或取消不再使用的配对。"), manage)
        for title, detail, action, question, work in (
            ("重置本机身份", "重新生成证书。所有设备都要重新配对。", "重置",
             "所有已配对的设备都要重新配对，正在进行的共享会断开。此操作无法撤销。", self.client.reset_identity),
            ("清除全部设置", "恢复到刚安装的状态，配对也会清除。", "清除",
             "快捷键、权限、界面设置和配对都会清除，正在进行的共享会断开。收到的文件和传输记录会保留。此操作无法撤销。",
             self.client.clear_settings),
        ):
            control = button(translate(action), "danger")
            control.connect("clicked", lambda _button, title=title, question=question, action=action, work=work:
                            self.ask(translate(title), translate(question), translate(action), lambda: self.reset(work)))
            line(reset, translate(title), translate(detail), control)

    def save_name(self):
        name = self.name_entry.get_text().strip()
        if self.closed or name == self.screen_name():
            return
        try:
            self.follow_controller()
            if self.peer:
                # The controller is known by its identity, so a new name needs no new pairing.
                peer = self.client.profile_settings(self.peer["host"], self.peer["port"], name, self.peer["fingerprint"])
                self.client.write_private(self.client.HOME / "peer.json", json.dumps(peer).encode())
                self.peer = peer
            else:
                self.client.profile_settings("localhost", self.client.PRODUCT_PORT, name, "00" * 32)
        except (OSError, ValueError) as error:
            describe(self.name_row, translate(str(error)))
            set_tone(self.name_row.detail, "warn")
            return
        describe(self.name_row, translate("使用主控布局中登记的屏幕名。"))
        set_tone(self.name_row.detail, "")
        self.save_ui(name=name)
        self.refresh_connection()

    def manage_pairing(self):
        sheet = Sheet(self.window, translate("已配对的设备"))
        if self.peer:
            code = self.client.pairing_code(self.peer["fingerprint"], self.local)
            remove = button(translate("取消配对"), "danger")

            def revoke(_button):
                sheet.close()
                self.perform(self.revoke_peer, self.refresh_saved_peer)

            remove.connect("clicked", revoke)
            line(card(sheet.body), self.host_name()[0], fill("配对码 %1", code), remove)
        else:
            sheet.body.append(label(translate("还没有配对过的设备。"), "soft"))
        sheet.answer(translate("完成"), "primary")
        return sheet.present()

    def revoke_peer(self):
        self.stop_service()
        self.client.activity("revoked", self.peer.get("host", ""))
        (self.client.HOME / "peer.json").unlink(missing_ok=True)

    def reset(self, work):
        def run():
            work()
            return True

        def done(succeeded):
            if succeeded:
                if work == self.client.clear_settings and (shortcut := self.shortcut()):
                    try:
                        shortcut.apply(DEFAULT_SHORTCUT)
                        shortcut.accel = DEFAULT_SHORTCUT
                    except (OSError, ValueError, subprocess.SubprocessError) as error:
                        print(f"DeskSkim file sharing shortcut: {error}")
                self.rebuild()

        self.perform(run, done)


def show(client):
    application = Gtk.Application(application_id=client.APP_ID)

    def startup(app):
        files = Gio.SimpleAction.new("files", None)
        files.connect("activate", open_files)
        app.add_action(files)
        quit_action = Gio.SimpleAction.new("quit", None)
        quit_action.connect("activate", lambda *_: app.quit())
        app.add_action(quit_action)
        app.deskskim_shortcut = WindowShortcut(app, client)
        app.deskskim_tray = StatusTray(app, translate)

    def open_files(*_args):
        active = application.get_active_window()
        view = getattr(active, "deskskim_view", None)
        if view and active.is_active() and view.recording:
            return
        application.activate()
        window = next(window for window in application.get_windows() if hasattr(window, "deskskim_view"))
        window.deskskim_view.select_page("files")

    def activate(app):
        window = next((window for window in app.get_windows() if hasattr(window, "deskskim_view")), None)
        (window or ProductWindow(app, client).window).present()

    def shutdown(app):
        for window in app.get_windows():
            if hasattr(window, "deskskim_view"):
                window.deskskim_view.phone.quit()
        app.deskskim_tray.close()
        app.deskskim_shortcut.close()

    application.connect("startup", startup)
    application.connect("activate", activate)
    application.connect("shutdown", shutdown)
    return application.run([])
