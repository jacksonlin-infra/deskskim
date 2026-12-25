"""Exercise the packaged receiver window on an isolated GTK display."""
import ast
import functools
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
CHINESE = re.compile("[\u4e00-\u9fff，。「」：（）]")


class TextTests(unittest.TestCase):
    def test_every_text_has_a_translation(self):
        messages = json.loads((HERE / "product-languages.json").read_text(encoding="utf-8"))
        for name in ("product_view.py", "product_desktop.py", "product_phone.py"):
            for node in ast.walk(ast.parse((HERE / name).read_text(encoding="utf-8"))):
                if isinstance(node, ast.Constant) and isinstance(node.value, str) and CHINESE.search(node.value):
                    if node.value != "简体中文":
                        self.assertIn(node.value, messages, name)


@unittest.skipUnless(os.environ.get("DESKSKIM_GTK_TEST_DISPLAY"), "requires an isolated GTK display")
class WindowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from product_view import Gtk
        cls.app = Gtk.Application(application_id="org.deskskim.Test." + cls.__name__)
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

        # Searches stay on this computer, where nobody answers unless a test does.
        self.silent = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.silent.bind(("127.0.0.1", 0))
        self.addCleanup(self.silent.close)
        self.discovery_port = self.silent.getsockname()[1]
        self.search_quickly(0.05)
        for target in (patch.object(client, "HOME", self.home), patch.object(client, "audio_targets", return_value=[]),
                       patch.object(client, "call_user", side_effect=systemctl)):
            mock = target.start()
            self.addCleanup(target.stop)
        self.systemctl = mock
        self.home.joinpath("language").write_text("zh")
        client.write_private(self.home / "identity.pem", self.identity)
        self.window = ProductWindow

    def search_quickly(self, interval):
        """Five rounds of this many seconds."""
        import product_discovery
        finder = functools.partial(type(product_discovery.Finder(None)), interval=interval, port=self.discovery_port,
                                   networks=lambda: [product_discovery.Network("127.0.0.1", 8, "127.0.0.1")])
        target = patch.object(product_discovery, "Finder", finder)
        target.start()
        self.addCleanup(target.stop)

    def controller(self, **profile):
        """Answers the searches from now on."""
        from test_product_discovery import Responder
        self.silent.close()
        responder = Responder(self.discovery_port, **profile)
        self.addCleanup(lambda: responder.socket.fileno() < 0 or responder.__exit__())
        return responder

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


class ReceiverWindowTests(WindowTests):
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

    def row(self, view, index=0):
        """What a line of the list shows: name, details, button, whether it can be clicked, and whether it stands out."""
        row = list(view.found.values())[index]
        control = row.connect_button
        return (row.title.get_text(), row.detail.get_text(), control.get_label(), control.get_sensitive(),
                control.has_css_class("primary"))

    def test_pairs_with_a_controller_from_the_list(self):
        self.controller(name="office-pc", system="Windows")
        view = self.open(paired=False)
        self.assertFalse(view.connection_view.get_visible())
        self.wait_for(lambda: view.found and not view.finder.searching)
        self.assertEqual(self.row(view), ("office-pc", "Windows，127.0.0.1", "连接", True, True))
        self.assertFalse(view.none_found.get_visible())
        self.assertEqual(view.home_detail.get_text(), "选一台主控，再核对两台电脑上的配对码。")
        self.assertEqual(view.address_row.detail.get_text(), "列表里没有时，填主控「添加设备」里显示的地址。")
        peer = {"host": "127.0.0.1", "port": self.client.PRODUCT_PORT, "name": "omarchy", "fingerprint": "cd" * 32}
        asked = threading.Event()
        self.addCleanup(asked.set)
        with patch.object(self.client, "pairing_candidate", side_effect=lambda *_: asked.wait(3) and peer) as candidate, \
                patch.object(self.client, "issue", return_value=None):
            # The list fills in the address, the rest is the pairing that a typed address starts.
            button = view.found[next(iter(view.found))].connect_button
            for answer in ("get_first_child", "get_last_child"):
                asked.clear()
                view.__dict__.pop("pairing_sheet", None)
                button.emit("clicked")
                self.assertEqual(view.address.get_text(), "127.0.0.1")
                self.assertEqual(self.row(view)[2:4], ("正在连接", False))
                asked.set()
                self.wait_for(lambda: hasattr(view, "pairing_sheet"))
                self.assertEqual(candidate.call_args.args[:2], ("127.0.0.1", self.client.PRODUCT_PORT))
                code = self.client.pairing_code(peer["fingerprint"], view.local)
                self.assertTrue(set(code.split("-")) <= set(self.texts(view.pairing_sheet.window)))
                self.assertFalse((self.home / "peer.json").exists())
                getattr(view.pairing_sheet.answers, answer)().emit("clicked")
                if answer == "get_first_child":  # they differ
                    self.settle()
                    self.assertEqual(self.row(view)[2:4], ("连接", True))
                    self.assertFalse((self.home / "peer.json").exists())
            self.wait_for(lambda: view.peer == peer and not view.busy)
        self.systemctl.assert_any_call("start", self.client.SERVICE, check=True)
        view.display_service("active", False, [])
        self.assertEqual(self.row(view)[2:], ("正在连接", False, False))
        view.display_service("active", False, [(0, "identity-changed", "x")])
        self.assertEqual(self.row(view)[2:], ("连接", True, False))
        view.display_service("active", True, [(0, "connected", "x")])
        self.assertTrue(view.connection_view.get_visible())
        self.assertFalse(view.found_panel.get_visible())
        self.assertEqual(view.address_row.detail.get_text(), "更换地址后，需要在两台电脑上重新核对配对码。")

    def test_the_paired_controller_needs_no_new_code(self):
        # It trusts this computer already and would show nothing to compare.
        fingerprint = "ab" * 32
        from product_discovery import identity_of
        self.controller(identity=identity_of(fingerprint))
        view = self.open()
        self.wait_for(lambda: view.found and not view.finder.searching)
        port = self.client.PRODUCT_PORT
        shown = {"host": "127.0.0.1", "port": port, "name": "omarchy", "fingerprint": fingerprint}
        with patch.object(self.client, "pairing_candidate", return_value=shown) as candidate, \
                patch.object(self.client, "controller_accepts", return_value=True) as accepts, \
                patch.object(self.client, "issue", return_value=None):
            next(iter(view.found.values())).connect_button.emit("clicked")
            self.wait_for(lambda: candidate.called and not view.busy)
            self.assertFalse(hasattr(view, "pairing_sheet"))
            # The name stays. The address is for the next start.
            self.assertEqual((view.peer["host"], view.address.get_text()), ("controller.local", "controller.local"))
            self.assertEqual(self.saved("peer.json")["host"], "controller.local")
            self.assertEqual(self.saved("found-address.json"), {"host": "controller.local", "address": "127.0.0.1"})
            self.assertEqual([call.args[0] for call in self.systemctl.call_args_list if call.args[0] in ("start", "stop")],
                             ["stop", "start"])
            view.display_service("active", False, [])
            self.assertEqual(self.row(view)[2:4], ("正在连接", False))
            view.display_service("inactive", False, [])

            # An address that was typed replaces the name.
            view.address.set_text("127.0.0.1")
            view.connect_to_address()
            self.wait_for(lambda: view.peer == shown and not view.busy)
            self.assertFalse(hasattr(view, "pairing_sheet"))

            # Another certificate is another controller, whatever the list says.
            view.address.set_text("127.0.0.2")
            candidate.return_value = {**shown, "host": "127.0.0.2", "fingerprint": "cd" * 32}
            asked = accepts.call_count
            view.connect_to_address(listed=True)
            self.wait_for(lambda: hasattr(view, "pairing_sheet"))
            self.assertEqual(accepts.call_count, asked)
            self.assertEqual(self.saved("peer.json"), shown)

    def test_a_controller_that_removed_this_computer_needs_the_code_again(self):
        fingerprint = "ab" * 32
        from product_discovery import identity_of
        self.controller(identity=identity_of(fingerprint))
        view = self.open()
        self.wait_for(lambda: view.found and not view.finder.searching)
        shown = {"host": "127.0.0.1", "port": self.client.PRODUCT_PORT, "name": "omarchy", "fingerprint": fingerprint}
        with patch.object(self.client, "pairing_candidate", return_value=shown), \
                patch.object(self.client, "controller_accepts", return_value=False), \
                patch.object(self.client, "issue", return_value=None):
            # Paired by a name, and then by the address that the list shows.
            for saved in ("controller.local", "127.0.0.1"):
                self.assertEqual(view.peer["host"], saved)
                view.__dict__.pop("pairing_sheet", None)
                next(iter(view.found.values())).connect_button.emit("clicked")
                self.wait_for(lambda: hasattr(view, "pairing_sheet"))
                code = self.client.pairing_code(fingerprint, view.local)
                self.assertTrue(set(code.split("-")) <= set(self.texts(view.pairing_sheet.window)))
                view.pairing_sheet.answers.get_last_child().emit("clicked")
                self.wait_for(lambda: view.peer == shown and not view.busy)

    def test_pairing_that_fails_can_be_tried_again(self):
        self.controller()
        view = self.open(paired=False)
        self.wait_for(lambda: view.found)
        with patch.object(self.client, "pairing_candidate", side_effect=OSError("refused")):
            next(iter(view.found.values())).connect_button.emit("clicked")
            self.wait_for(lambda: not view.busy)
        self.assertEqual(self.row(view)[2:4], ("连接", True))
        self.assertEqual(view.feedback.get_text(), "refused")

    def test_says_when_no_controller_answers(self):
        self.search_quickly(0.2)
        view = self.open(paired=False)
        self.assertTrue(view.finder.searching)
        self.assertEqual(view.none_found.title.get_text(), "正在找主控…")
        self.assertEqual(view.home_detail.get_text(), "等它出现在列表里，或者直接填地址。")
        self.assertEqual((view.search_again.get_opacity(), view.search_again.get_sensitive()), (0, False))
        self.wait_for(lambda: not view.finder.searching)
        self.assertEqual(view.none_found.title.get_text(), "没有找到主控")
        self.assertEqual(view.home_detail.get_text(), "再找一次，或者直接填地址。")
        self.assertEqual((view.search_again.get_opacity(), view.search_again.get_label()), (1, "再找一次"))
        # It does not go on by itself.
        self.settle(0.3)
        self.assertFalse(view.finder.searching)
        responder = self.controller()
        view.search_again.emit("clicked")
        self.wait_for(lambda: view.found)
        self.assertGreater(responder.asked, 0)
        self.assertEqual((view.search_again.get_opacity(), view.search_again.get_label()), (1, "正在找…"))
        # Who is gone leaves the list after the next search.
        responder.__exit__()
        view.finder.stop()
        view.search_again.emit("clicked")
        self.assertTrue(view.found)
        self.wait_for(lambda: not view.finder.searching)
        self.assertFalse(view.found)
        self.assertTrue(view.none_found.get_visible())

    def test_searches_only_while_the_list_is_on_screen(self):
        self.search_quickly(0.5)
        responder = self.controller()
        view = self.open()
        self.wait_for(lambda: view.found)
        # The real state of the service would end the pretended connection.
        self.module.GLib.source_remove(view.timers.pop(0))
        for hide, show in (
            (lambda: view.select_page("files"), lambda: view.select_page("devices")),
            (lambda: view.window.set_visible(False), lambda: view.window.present()),
            (lambda: view.display_service("active", True, [(0, "connected", "x")]),
             lambda: view.display_service("active", False, [(0, "disconnected", "x")])),
        ):
            hide()
            self.settle()
            self.assertFalse(view.finder.searching)
            asked = responder.asked
            self.settle(0.8)
            self.assertEqual(responder.asked, asked)
            show()
            self.wait_for(lambda: view.finder.searching and view.found)
        # Covered by something else, or on another workspace.
        if view.window.find_property("suspended"):
            with patch.object(view.window, "get_property", return_value=True):
                view.follow_window()
                self.assertFalse(view.finder.searching)
            view.follow_window()
            self.assertTrue(view.finder.searching)
        finder = view.finder
        view.close()
        self.assertFalse(finder.searching)

    def test_several_controllers(self):
        from product_discovery import Controller
        view = self.open(paired=False)
        self.wait_for(lambda: view.checked and not view.finder.searching)
        office = Controller("office-pc", "Windows", "a" * 64, 24881, ["192.0.2.20"])
        other = Controller("<b>home</b>", "", "b" * 64, 25000, ["192.0.2.35"])
        view.finder.controllers = [office, other]
        for controller in view.finder.controllers:
            view.show_found_controller(controller)
        self.assertEqual(self.row(view), ("office-pc", "Windows，192.0.2.20", "连接", True, False))
        self.assertEqual(self.row(view, 1), ("<b>home</b>", "192.0.2.35:25000", "连接", True, False))
        with patch.object(view, "probe_peer") as probe:
            view.found["b" * 64].connect_button.emit("clicked")
            probe.assert_not_called()
            self.assertIn("端口 25000", view.feedback.get_text())
            view.found["a" * 64].connect_button.emit("clicked")
            probe.assert_called_once_with("192.0.2.20", True)
        # Another address for the same one changes its line.
        view.show_found_controller(Controller("office-pc", "Windows", "a" * 64, 24881, ["192.0.2.21"]))
        self.assertEqual((len(view.found), self.row(view)[1]), (2, "Windows，192.0.2.21"))
        view.finder.controllers = [office]
        view.search_finished()
        self.assertEqual((len(view.found), self.row(view)[4]), (1, True))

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

    def shown_sound(self, view):
        return view.returning.detail.get_text(), view.returning.detail.has_css_class("warn")

    def test_the_sound_stays_here_until_the_user_turns_it_on(self):
        view = self.open(microphone=True)
        view.select_page("audio")
        self.assertIn(("audio", "声音"), self.module.SECTIONS)
        self.assertFalse(view.returning.control.get_active())
        view.display_service("active", True, [(0, "connected", "x")])
        self.assertFalse(view.apply_bar.get_visible())
        view.returning.control.set_active(True)
        self.assertIs(self.saved("permissions.json")["return_audio"], True)
        self.assertIs(self.saved("permissions.json")["microphone"], True)
        # The running connection was started without it.
        self.assertTrue(view.apply_bar.get_visible())
        self.client.return_state_path().write_text("playing")
        view.refresh_returning()
        usual = "鼠标移到这台电脑，或主控对它开启 Sound Stick 时，声音改从主控播放，这台电脑的扬声器不响。", False
        self.assertEqual(self.shown_sound(view), usual)
        again = self.open(**self.saved("permissions.json"))
        self.assertTrue(again.returning.control.get_active())
        again.returning.control.set_active(False)
        self.assertIs(self.saved("permissions.json")["return_audio"], False)

    def test_says_how_its_sound_is_doing(self):
        view = self.open(return_audio=True)
        view.select_page("audio")
        usual = self.shown_sound(view)
        view.display_service("active", True, [(0, "connected", "x")])
        for state, words, problem in (
                ("", usual[0], False), ("connecting", usual[0], False), ("standby", "已就绪", False), ("playing", "听不到时，看主控的「设置 → 声音」", False),
                ("controller-too-old", "更新主控的 DeskSkim，再重新连接", True), ("controller-cannot-play", "目前只有 Windows 主控支持", True),
                ("unsupported", "安装并启动 PipeWire 后重新连接", True), ("failed", "主控要用 Windows，DeskSkim 要更新到最新版", True),
                ("disconnected", "断开主控再重新连接就能恢复", True)):
            with self.subTest(state=state):
                self.client.return_state_path().write_text(state)
                view.display_service("active", True, [(0, "connected", "x")])
                text, warned = self.shown_sound(view)
                self.assertIn(words, text)
                self.assertEqual(warned, problem)
        # Without a connection the last state says nothing.
        view.display_service("active", False, [(0, "disconnected", "x")])
        self.assertEqual(self.shown_sound(view), usual)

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

    def test_shortcuts_take_only_ordinary_keys(self):
        Gdk = self.module.Gdk
        view = self.open()
        held = Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.ALT_MASK
        with patch.object(view, "shortcut") as shortcut:
            shortcut.return_value.accel = "<Control>numbersign"
            view.select_page("general")
            # One that was set before stays.
            view.set_recording(False)
            self.assertIn("#", " ".join(self.texts(view.shortcut_keys)))
            view.shortcut_edit.emit("clicked")
            for name in ("numbersign", "minus", "section", "dead_acute", "KP_1", "KP_Home", "KP_Add", "KP_Enter"):
                view.record_shortcut(None, Gdk.keyval_from_name(name), 0, held)
                self.assertEqual(view.shortcut_row.detail.get_text(), "这里不支持符号键和小键盘，请换一个键。", name)
                self.assertTrue(view.recording)
            shortcut.return_value.save.assert_not_called()
            for name in ("a", "eacute", "7", "space", "Return", "Left", "F5", "Home"):
                view.set_recording(True)
                view.record_shortcut(None, Gdk.keyval_from_name(name), 0, held)
                self.assertFalse(view.recording, name)
                shortcut.return_value.save.assert_called_with(self.module.Gtk.accelerator_name(Gdk.keyval_from_name(name), held))
            view.set_recording(True)
            view.record_shortcut(None, Gdk.KEY_BackSpace, 0, Gdk.ModifierType(0))
            shortcut.return_value.save.assert_called_with("")

    def test_incoming_files_and_cards(self):
        Gtk, Gio = self.module.Gtk, self.module.Gio
        view = self.open(files=True)
        # Nothing answers here, and an empty answer would take the devices away again.
        self.module.GLib.source_remove(view.timers.pop(1))
        self.module.GLib.source_remove(view.timers.pop(0))
        self.settle()
        # Without other computers the phone is still there.
        self.assertTrue(view.file_empty.get_visible() and view.phone_card.get_visible() and view.file_cards.get_visible())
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
        self.assertEqual(view.peer_row.progress.get_fraction(), 0.4)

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

    def test_shows_the_address_the_service_found(self):
        view = self.open()
        view.save_ui(knownHost={"address": "controller.local", "name": "Studio", "system": "macOS"})
        moved = dict(self.saved("peer.json"), host="192.0.2.9")
        self.client.write_private(self.home / "peer.json", json.dumps(moved).encode())
        view.display_service("active", False, [])
        self.assertEqual(view.peer, moved)
        self.assertEqual(view.address.get_text(), "192.0.2.9")
        self.assertEqual(view.host_name(), ("Studio", "macOS"))
        self.assertFalse(view.apply_bar.get_visible())
        # What the user is typing stays, and saving the name keeps the new address.
        view.address.set_text("192.0.2.50")
        moved["host"] = "192.0.2.10"
        self.client.write_private(self.home / "peer.json", json.dumps(moved).encode())
        view.name_entry.set_text("desk-two")
        view.save_name()
        self.assertEqual(self.saved("peer.json"), dict(moved, name="desk-two"))
        self.assertEqual(view.address.get_text(), "192.0.2.50")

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


FAKE_PHONE_SERVICE = """
import json, os, select, sys
home = os.path.dirname(os.environ["DESKSKIM_PEER_DIR"])
log = open(home + "/phone-log", "a", buffering=1)
script = home + "/phone-says"
said = os.path.getsize(script) if os.path.exists(script) else 0
print(json.dumps({"op": "run", "pid": os.getpid()}), file=log)
linked, pending = False, b""

def leave(reason):
    try:
        if reason:
            os.write(1, json.dumps({"op": "ended", "reason": reason}).encode() + b"\\n")
    except OSError:
        pass  # the window has gone
    os._exit(0)

while True:
    if select.select([0], [], [], 0.01)[0]:
        data = os.read(0, 65536)
        if not data and not os.path.exists(home + "/phone-hangs"):
            leave("")
        *lines, pending = (pending + data).split(b"\\n")
        for line in lines:
            command = json.loads(line)
            print(json.dumps(dict(command, line=len(line) + 1)), file=log)
            if os.path.exists(home + "/phone-hangs"):
                continue
            if command["op"] == "disconnect":
                leave("disconnected")
            if command["op"] == "window" and not command["open"] and not linked:
                leave("closed")
    if os.path.exists(script) and os.path.getsize(script) > said:
        with open(script, "rb") as stream:
            stream.seek(said)
            text = stream.read()
        said += len(text)
        for line in text.splitlines(True):
            event = json.loads(line)
            if event["op"] == "crash":
                os._exit(1)
            linked = linked or event["op"] == "phone"
            os.write(1, line)
            if event["op"] == "ended":
                os._exit(0)
"""


class PhoneTests(WindowTests):
    """The window against a stand-in for the phone service. The last test uses the real one."""

    def setUp(self):
        super().setUp()
        program = self.home / "phone-service"
        program.write_text(f"#!{sys.executable} -IS\n" + FAKE_PHONE_SERVICE)
        program.chmod(0o755)
        target = patch.object(self.client, "companion", return_value=program)
        target.start()
        self.addCleanup(target.stop)
        firewall = patch.object(self.module.product_phone, "FIREWALL_SETTINGS", self.home / "ufw.conf")
        firewall.start()
        self.addCleanup(firewall.stop)
        self.addCleanup(self.check_nothing_runs)

    # Runs after every window has closed.
    def check_nothing_runs(self):
        for number in [entry["pid"] for entry in self.heard("run")]:
            self.assertFalse(Path(f"/proc/{number}").exists(), "a phone service was left behind")

    def heard(self, op=None):
        log = self.home / "phone-log"
        # The service may be in the middle of a long line. Only lines with an end count.
        text = log.read_text().rpartition("\n")[0] if log.exists() else ""
        entries = [json.loads(line) for line in text.splitlines()]
        return [entry for entry in entries if op in (None, entry["op"])]

    def say(self, *events):
        with (self.home / "phone-says").open("a") as stream:
            stream.write("".join(json.dumps(event) + "\n" for event in events))

    def code(self, port=24882, encrypted=False):
        rows = ["1" * 29] * 29
        url = f"{'https' if encrypted else 'http'}://192.168.1.20:{port}/#k7qm2x"
        return {"op": "qr", "url": url, "address": "192.168.1.20", "port": port, "encrypted": encrypted, "size": 29,
                "rows": rows}

    def show_code(self, view, **options):
        """Opens the QR window, up to the point where a phone can scan."""
        view.phone_show.emit("clicked")
        self.started()
        self.say(self.code(**options))
        self.wait_for(lambda: view.phone.state == "waiting")
        return view.phone_dialog

    def started(self, count=1):
        self.wait_for(lambda: len(self.heard("start")) == count)

    def connect(self, view, name="iPhone"):
        dialog = self.show_code(view) if not view.phone_dialog else view.phone_dialog
        self.say({"op": "phone", "type": "iphone", "name": name})
        self.wait_for(lambda: view.phone.linked)
        return dialog

    def file(self, name, content="content"):
        path = self.home / name
        path.write_text(content)
        return str(path)

    def drop(self, view, *paths, peer=None):
        from product_view import Gio, PHONE
        return view.send_files([Gio.File.new_for_path(path) for path in paths], peer or PHONE)

    def added(self, number, path, size=1000):
        return {"op": "added", "file": {"id": number, "name": Path(path).name, "size": size, "path": path}}

    def moving(self, number, direction="out", **fields):
        return {"op": "transfer", "id": number, "direction": direction, "file": "", "name": "", "bytes": 0, "total": 1000,
                "state": "running", "path": "", "error": "", **fields}

    def rows(self, view):
        return [(row.title.get_text(), row.detail.get_text()) for row in self.in_order(view.phone_rows)]

    @staticmethod
    def in_order(rows):
        child, found = rows.box.get_first_child(), []
        while child:
            if child in rows.rows.values():
                found.append(child)
            child = child.get_next_sibling()
        return found

    def visible(self, widget):
        """The texts somebody can read."""
        if not widget.get_visible():
            return []
        Gtk = self.module.Gtk
        found = [widget.get_text()] if isinstance(widget, Gtk.Label) else []
        child = widget.get_first_child()
        while child:
            found += self.visible(child)
            child = child.get_next_sibling()
        return found

    def test_card_opens_the_code_and_closing_ends_it(self):
        view = self.open()
        self.assertEqual(view.phone_state.get_text(), "未连接，扫码就能互传文件")
        self.assertEqual(view.phone_type.get_text(), "iPhone 或安卓")
        self.assertFalse(self.heard())
        view.phone_show.emit("clicked")
        dialog = view.phone_dialog
        self.assertTrue(dialog.window.get_modal())
        self.assertIn("正在准备二维码", self.visible(dialog.window))
        self.assertFalse(dialog.safety.get_visible())
        self.started()
        start = self.heard("start")[0]
        self.assertEqual((start["encrypted"], start["computer"]), (False, view.screen_name()))
        self.say(self.code())
        self.wait_for(lambda: dialog.address.get_text())
        self.assertEqual(dialog.address.get_text(), "192.168.1.20:24882/#k7qm2x")
        self.assertIn("正在等手机扫码", self.visible(dialog.window))
        self.assertIn("没有加密", dialog.safety.get_text())
        self.assertFalse(dialog.steps.get_visible() or dialog.network_row.get_visible())
        self.assertLessEqual(dialog.window.get_width(), 470)
        dialog.shut.emit("clicked")
        self.wait_for(lambda: view.phone.state == "idle")
        self.assertEqual(self.heard("window")[0]["open"], False)
        self.assertIsNone(view.phone_dialog)
        self.assertEqual(view.phone_state.get_text(), "未连接，扫码就能互传文件")
        # Every code is a new run of the service.
        self.show_code_again(view)
        self.assertEqual(len(self.heard("run")), 2)

    def show_code_again(self, view):
        count = len(self.heard("start")) + 1
        view.phone_show.emit("clicked")
        self.started(count)
        self.say(self.code())
        self.wait_for(lambda: view.phone.state == "waiting")
        return view.phone_dialog

    def test_a_phone_that_left_the_page_is_not_shown_as_connected(self):
        view = self.open()
        dialog = self.connect(view)
        self.assertFalse(dialog.again.get_visible() or view.phone_show.get_visible())
        self.say({"op": "presence", "present": False})
        self.wait_for(lambda: view.phone.away)
        self.assertEqual((dialog.heading.get_text(), view.phone_state.get_text()), ("手机不在网页上", "手机不在网页上"))
        self.assertEqual(dialog.saved.get_text(), "在手机上切回网页就能接着传。网页已经关掉的话，重新显示二维码再扫一次。")
        self.assertFalse(view.phone_dot.has_css_class("live") or view.phone_dot.has_css_class("warn"))
        self.assertTrue(dialog.again.get_visible() and dialog.leave.get_visible() and dialog.linked_page.get_visible())
        # The card keeps its buttons, so the cards stay where they are.
        self.assertTrue(view.phone_choose.get_visible() and view.phone_leave.get_visible() and not view.phone_show.get_visible())
        self.assertFalse(dialog.again.has_css_class("primary"))
        # Files can still be added. They wait for the phone to come back.
        path = self.file("later.pdf")
        self.assertTrue(self.drop(view, path))
        self.wait_for(lambda: self.heard("add"))
        self.say(self.added("1", path))
        self.wait_for(lambda: self.rows(view) == [("later.pdf", "发到 iPhone，1000 B，等手机下载")])

        self.say({"op": "presence", "present": True})
        self.wait_for(lambda: not view.phone.away)
        self.assertEqual((dialog.heading.get_text(), view.phone_state.get_text()), ("iPhone 已连接", "已连接"))
        self.assertTrue(view.phone_dot.has_css_class("live") and dialog.saved.get_text().startswith("手机发来的文件会保存到"))
        self.assertFalse(dialog.again.get_visible() or view.phone_show.get_visible())
        self.assertEqual(len(self.rows(view)), 1)

        # A new code ends the old connection, and its files stay from the next phone.
        self.say({"op": "presence", "present": False})
        self.wait_for(lambda: view.phone.away)
        dialog.again.emit("clicked")
        self.started(2)
        self.assertEqual(len(self.heard("disconnect")), 1)
        self.assertFalse(view.phone.away or view.phone.linked)
        self.say(self.code(), {"op": "phone", "type": "android", "name": "Android"})
        self.wait_for(lambda: view.phone.linked)
        self.assertEqual((view.phone_state.get_text(), self.rows(view)), ("已连接", []))
        self.assertEqual(len(self.heard("add")), 1)

        # The page was closed for good.
        self.say({"op": "presence", "present": False}, {"op": "ended", "reason": "phone"})
        self.wait_for(lambda: view.phone.state == "ended")
        self.assertFalse(view.phone.away)
        self.assertEqual((view.phone_dialog.heading.get_text(), view.phone_state.get_text()), ("Android 已断开", "Android 已断开"))

    def test_code_is_dark_on_white_with_a_margin(self):
        import cairo
        view = self.open()
        dialog = self.show_code(view)
        for mode in ("dark", "light"):
            view.appearance.buttons[mode].emit("clicked")
            surface = cairo.ImageSurface(cairo.Format.RGB24, 222, 222)
            dialog.code.draw(None, cairo.Context(surface), 222, 222)
            data, stride = surface.get_data(), surface.get_stride()
            dark = [x for x in range(222) if data[111 * stride + 4 * x] == 0]
            module = 222 // 37
            self.assertEqual(len(dark), 29 * module)
            self.assertGreaterEqual(dark[0], 4 * module)
            self.assertLess(dark[-1], 222 - 4 * module)
            self.assertEqual(data[111 * stride + 4 * 5], 255)

    def test_files_wait_for_the_phone(self):
        view = self.open()
        first, second = self.file("a %2 report.pdf"), self.file("b.txt")
        self.assertTrue(self.drop(view, first))
        dialog = view.phone_dialog
        self.assertIsNotNone(dialog)
        self.assertEqual(self.drop(view, second), True)
        self.wait_for(lambda: len(self.heard("add")) == 2)
        self.assertEqual([entry["op"] for entry in self.heard()][:3], ["run", "start", "add"])
        self.say(self.code(), self.added("1", first))
        self.wait_for(lambda: dialog.wanted.get_visible())
        self.assertEqual(dialog.wanted.get_text(), "扫码后就能下载 a %2 report.pdf")
        self.say(self.added("2", second))
        self.wait_for(lambda: dialog.wanted.get_text() == "扫码后就能下载 2 个文件")
        # The page behind shows them only once somebody can fetch them.
        self.assertFalse(view.file_task.get_visible())
        self.connect(view)
        self.assertEqual(dialog.heading.get_text(), "iPhone 已连接")
        self.assertEqual(self.rows(view), [("b.txt", "发到 iPhone，1000 B，等手机下载"),
                                           ("a %2 report.pdf", "发到 iPhone，1000 B，等手机下载")])
        self.assertTrue(view.file_task.get_visible() and not view.peer_row.get_visible())
        self.assertEqual(view.phone_state.get_text(), "已连接")
        self.assertTrue(view.phone_choose.get_visible() and not view.phone_show.get_visible())
        # A new code offers what nobody has fetched to the next phone only if no phone was there.
        dialog.close()
        view.phone_leave.emit("clicked")
        self.assertEqual(view.phone.state, "idle")
        self.assertFalse(view.file_task.get_visible())
        self.show_code_again(view)
        self.assertEqual(len(self.heard("add")), 2)

    def test_files_of_an_unused_code_move_to_the_next_one(self):
        view = self.open()
        path = self.file("a.pdf")
        self.drop(view, path)
        self.started()
        self.say(self.code(), self.added("1", path), {"op": "ended", "reason": "idle"})
        dialog = view.phone_dialog
        self.wait_for(lambda: dialog.again.get_visible())
        self.assertEqual(dialog.heading.get_text(), "10 分钟没有手机连接，二维码已失效")
        self.assertEqual(view.phone_state.get_text(), dialog.heading.get_text())
        dialog.again.emit("clicked")
        self.started(2)
        self.wait_for(lambda: len(self.heard("add")) == 2)
        self.assertEqual(self.heard("add")[1]["paths"], [path])

    def test_what_was_chosen_for_one_phone_stays_from_the_next(self):
        from product_view import Gio, Gtk, PHONE
        view = self.open()
        dialog = self.connect(view)
        path = self.file("private.pdf")

        class Files:
            def get_n_items(self):
                return 1

            def get_item(self, _index):
                return Gio.File.new_for_path(path)

        class Picker:
            def set_select_multiple(self, _several):
                pass

            def connect(self, _signal, done):
                self.done = done

            def show(self):
                pass

            def get_files(self):
                return Files()

            def destroy(self):
                pass

        picker = Picker()
        with patch.object(self.module.Gtk.FileChooserNative, "new", return_value=picker) as new:
            view.choose_file(PHONE)
        self.assertIs(new.call_args.args[1], dialog.window)
        self.say({"op": "ended", "reason": "phone"})
        self.wait_for(lambda: view.phone.state == "ended")
        dialog.again.emit("clicked")
        self.started(2)
        self.say(self.code(), {"op": "phone", "type": "android", "name": "Android"})
        self.wait_for(lambda: view.phone.linked)
        picker.done(picker, Gtk.ResponseType.ACCEPT)
        self.assertEqual(dialog.note.get_text(), "连接已经结束，文件没有发送。")
        self.assertEqual(view.file_message.get_text(), "连接已经结束，文件没有发送。")

        # The same for a folder that is still being packed.
        folder = self.home / "Folder"
        folder.mkdir()
        made = self.home / "packed"
        go = threading.Event()

        def pack(_folder, *_args):
            go.wait(3)
            made.mkdir()
            (made / "Folder.zip").write_text("zip")
            return str(made / "Folder.zip")

        with patch.object(self.client, "pack_folder", side_effect=pack):
            self.assertTrue(self.drop(view, str(folder)))
            self.assertIn("正在压缩", dialog.note.get_text())
            self.say({"op": "ended", "reason": "phone"})
            self.wait_for(lambda: view.phone.state == "ended")
            dialog.again.emit("clicked")
            self.started(3)
            go.set()
            self.wait_for(lambda: not view.file_packing)
        self.assertEqual(dialog.note.get_text(), "连接已经结束，文件没有发送。")
        self.assertFalse(made.exists())
        self.assertFalse(self.heard("add"))

    def drag(self, view, paths, peer=None):
        """Lets go of files the way a file manager offers them. Returns the action once the names have been read."""
        from product_view import Gdk, Gio, PHONE
        names = "".join(Gio.File.new_for_path(path).get_uri() + "\r\n" for path in paths).encode()

        class Drop:
            action = None

            def get_formats(self):
                return Gdk.ContentFormats.new(["text/uri-list"])

            def read_async(self, _types, _priority, _cancel, done):
                done(self, None)

            def read_finish(self, _result):
                return Gio.MemoryInputStream.new_from_bytes(GLib.Bytes.new(names)), "text/uri-list"

            def finish(self, action):
                self.action = action

        GLib, drop = self.module.GLib, Drop()
        self.assertTrue(view.drop_file(None, drop, 0, 0, peer or PHONE))
        return drop, len(names)

    def test_long_drops_arrive_whole(self):
        from product_view import Gdk
        view = self.open()
        folder = self.home / ("旅行照片" * 15) / ("第一天" * 20)
        folder.mkdir(parents=True)
        paths = [str(folder / f"{index:03}.jpg") for index in range(100)]
        for path in paths:
            Path(path).touch()
        # On the card before a phone is connected, then in the QR window.
        for count in (1, 2):
            drop, size = self.drag(view, paths)
            self.assertGreater(size, 64 * 1024)
            self.wait_for(lambda: drop.action is not None)
            self.assertEqual(drop.action, Gdk.DragAction.COPY)
            self.assertIsNotNone(view.phone_dialog)
            self.wait_for(lambda: sum(len(entry["paths"]) for entry in self.heard("add")) == count * 100)
            self.assertEqual([path for entry in self.heard("add") for path in entry["paths"]][-100:], paths)
            if count == 1:
                self.connect(view)

    def test_drop_does_not_wait_for_another_phone(self):
        from product_view import Gdk
        view = self.open()
        self.connect(view).close()
        drop, _size = self.drag(view, [self.file("private.pdf")])
        # The phone leaves while the names are being read.
        view.phone.handle({"op": "ended", "reason": "phone"})
        self.wait_for(lambda: drop.action is not None)
        self.assertEqual(drop.action, Gdk.DragAction(0))
        self.assertIsNone(view.phone_dialog)
        self.assertEqual(view.file_message.get_text(), "连接已经结束，文件没有发送。")
        self.assertEqual(len(self.heard("run")), 1)

    def test_folder_waits_for_the_scan(self):
        view = self.open()
        folder = self.home / "Holiday"
        folder.mkdir()
        (folder / "a.txt").write_text("a")
        self.assertTrue(self.drop(view, str(folder)))
        self.assertIsNotNone(view.phone_dialog)
        self.wait_for(lambda: self.heard("add"))
        self.assertTrue(self.heard("add")[0]["paths"][0].endswith("/Holiday.zip"))
        self.assertFalse(view.phone_dialog.note.get_visible())

    def test_network_choice(self):
        view = self.open()
        view.save_ui(phoneNetwork="en1")
        dialog = self.show_code(view)
        self.assertEqual(self.heard("start")[0]["network"], "en1")
        networks = [{"id": "en0", "name": "Wi-Fi", "address": "192.168.1.20"},
                    {"id": "en1", "name": "有线", "address": "10.0.0.5"}]
        self.say({"op": "networks", "selected": "en1", "networks": networks})
        self.wait_for(dialog.network_row.get_visible)
        self.assertEqual([dialog.network_names.get_string(index) for index in range(2)],
                         ["Wi-Fi，192.168.1.20", "有线，10.0.0.5"])
        self.assertEqual(dialog.network.get_selected(), 1)
        # What the service reports is not a choice.
        self.assertFalse(self.heard("network"))
        dialog.network.set_selected(0)
        self.wait_for(lambda: self.heard("network"))
        self.assertEqual(self.heard("network")[0]["id"], "en0")
        self.assertEqual(view.ui["phoneNetwork"], "en0")
        self.say({"op": "networks", "selected": "en0", "networks": networks[:1]})
        self.wait_for(lambda: not dialog.network_row.get_visible())
        self.assertEqual(len(self.heard("network")), 1)

    def test_every_file_has_its_own_row(self):
        view = self.open()
        dialog = self.connect(view)
        first, second = self.file("a.pdf"), self.file("b.pdf")
        self.drop(view, first, second)
        self.say(self.added("1", first), self.added("2", second),
                 self.moving("t1", file="1", bytes=250), self.moving("t2", file="1", bytes=500),
                 self.moving("up", "in", name="IMG.jpg", bytes=100))
        self.wait_for(lambda: len(self.rows(view)) == 4)
        self.assertEqual(self.rows(view), [
            ("IMG.jpg", "来自 iPhone，100 B，共 1000 B"), ("a.pdf", "发到 iPhone，250 B，共 1000 B"),
            ("a.pdf", "发到 iPhone，500 B，共 1000 B"), ("b.pdf", "发到 iPhone，1000 B，等手机下载")])
        self.assertEqual(view.phone_state.get_text(), "已连接，正在传输 3 个文件")
        progress = [row.progress.get_fraction() for row in self.in_order(view.phone_rows)]
        self.assertEqual(progress, [0.1, 0.25, 0.5, 0])
        self.assertEqual(len(dialog.rows.rows), 4)
        self.assertEqual([row.has_css_class("below") for row in self.in_order(view.phone_rows)], [False, True, True, True])

        # Two downloads of one file stop one by one, the last one takes the file off the list.
        rows = self.in_order(view.phone_rows)
        rows[0].cancel.emit("clicked")
        rows[2].cancel.emit("clicked")
        rows[3].cancel.emit("clicked")
        self.wait_for(lambda: self.heard("remove"))
        self.assertEqual([entry["id"] for entry in self.heard("cancel")], ["up", "t2"])
        self.assertEqual([entry["id"] for entry in self.heard("remove")], ["2"])
        self.say(self.moving("up", "in", name="IMG.jpg", state="cancelled"), self.moving("t2", file="1", state="cancelled"))
        self.wait_for(lambda: len(self.rows(view)) == 1)
        self.in_order(view.phone_rows)[0].cancel.emit("clicked")
        self.wait_for(lambda: len(self.heard("remove")) == 2)
        self.assertEqual(self.heard("remove")[1]["id"], "1")
        self.assertFalse(view.file_task.get_visible())

    def test_how_downloads_and_uploads_end(self):
        view = self.open()
        dialog = self.connect(view)
        path = self.file("a.pdf")
        self.drop(view, path)
        self.say(self.added("1", path))
        for state, error, text in (("failed", "connection", "发到 iPhone，1000 B，没有传完，等手机重新下载"),
                                   ("cancelled", "", "发到 iPhone，1000 B，已取消，手机可以重新下载"),
                                   ("failed", "source", "文件改过了，请重新添加")):
            number = state + error
            self.say(self.moving(number, file="1", bytes=1), self.moving(number, file="1", state=state, error=error))
            self.wait_for(lambda: self.rows(view) == [("a.pdf", text)])
        self.assertEqual(dialog.note.get_text(), "「a.pdf」改过了，手机下载不了。请重新添加。")
        row = self.in_order(view.phone_rows)[0]
        self.assertTrue(row.again.get_visible())
        row.again.emit("clicked")
        self.wait_for(lambda: len(self.heard("add")) == 2)
        self.assertEqual(self.heard("remove")[0]["id"], "1")
        self.say(self.added("2", path), self.moving("t", file="2"), self.moving("t", file="2", state="done", bytes=1000))
        self.wait_for(lambda: not self.rows(view) and dialog.rows.rows)
        self.assertEqual([row.detail.get_text() for row in self.in_order(dialog.rows)], ["发到 iPhone，1000 B，已送达"])

        self.say(self.moving("u1", "in", name="x.jpg", state="done", path="/files/x (2).jpg"),
                 self.moving("u2", "in", name="y.jpg", state="failed", error="disk"))
        self.wait_for(lambda: len(dialog.rows.rows) == 3)
        shown = {row.title.get_text(): row.detail.get_text() for row in self.in_order(dialog.rows)}
        self.assertEqual(shown["x (2).jpg"], "来自 iPhone，1000 B，已保存")
        self.assertEqual(shown["y.jpg"], "来自 iPhone，1000 B，没有传完")
        self.assertEqual(dialog.note.get_text(), "「y.jpg」没有保存，请检查接收文件夹和磁盘空间。")
        self.say(self.moving("u3", "in", name="z.jpg", state="failed", error="connection"))
        self.wait_for(lambda: dialog.note.get_text() == "「z.jpg」没有传完，请在手机上重新发送。")

    def test_computers_and_the_phone_share_the_list(self):
        view = self.open()
        self.connect(view)
        path = self.file("a.pdf")
        self.drop(view, path)
        self.say(self.added("1", path))
        self.wait_for(lambda: self.rows(view))
        transfer = {"stage": "sending", "direction": "out", "peer": "windows", "name": "b.zip", "bytes": 5, "total": 10}
        devices = {"windows": {"name": "Windows", "caps": 12}, "mac": {"name": "Mac", "caps": 12}}
        view.display_peers({"self": "local", "devices": devices, "transfer": transfer})
        self.assertTrue(view.peer_row.get_visible() and self.rows(view))
        self.assertIs(view.peer_row.get_next_sibling(), self.in_order(view.phone_rows)[0])
        self.assertTrue(self.in_order(view.phone_rows)[0].has_css_class("below"))
        # The phone comes after the computers, whatever comes and goes.
        cards = [view.file_cards.get_child_at_index(index).get_child() for index in range(3)]
        self.assertEqual(cards, [*view.file_cards_list, view.phone_card])
        with patch.object(view, "peer_command") as command:
            view.peer_row.actions.get_first_child().emit("clicked")
            command.assert_called_once_with({"op": "cancel"})
        view.display_peers({"self": "local", "devices": {}})
        self.assertTrue(view.file_task.get_visible() and not view.peer_row.get_visible())
        self.assertFalse(self.in_order(view.phone_rows)[0].has_css_class("below"))
        self.assertIs(view.file_cards.get_child_at_index(0).get_child(), view.phone_card)
        self.assertIsNone(view.file_cards.get_child_at_index(1))

    def test_encryption_starts_off_and_counts_from_the_next_code(self):
        view = self.open()
        self.assertFalse(view.encrypt_phone.control.get_active())
        dialog = self.show_code(view)
        view.encrypt_phone.control.set_active(True)
        self.assertIs(view.ui["encryptPhone"], True)
        self.settle()
        self.assertEqual(len(self.heard("start")), 1)
        self.assertIn("没有加密", dialog.safety.get_text())
        dialog.close()
        self.wait_for(lambda: view.phone.state == "idle")
        dialog = self.show_code_again(view)
        self.assertIs(self.heard("start")[1]["encrypted"], True)
        self.say(self.code(encrypted=True))
        self.wait_for(dialog.steps.get_visible)
        self.assertEqual(dialog.safety.get_text(), "传输已加密。")
        self.assertTrue(dialog.address.get_text().startswith("https://"))
        self.assertTrue(dialog.warning.get_visible())

    def test_only_a_clear_yes_turns_encryption_on(self):
        self.home.joinpath("ui.json").write_text('{"encryptPhone": "false", "phoneNetwork": 3}')
        view = self.open()
        self.assertEqual({key: view.phone_options()[key] for key in ("encrypted", "network")},
                         {"encrypted": False, "network": ""})
        self.assertFalse(view.encrypt_phone.control.get_active())

    def test_every_ending_is_explained(self):
        view = self.open()
        dialog = self.connect(view)
        titles = {"phone": ("iPhone 已断开", False), "idle": ("10 分钟没有传输，已自动断开", False),
                  "locked": ("电脑锁屏了，手机已自动断开", False), "sleep": ("电脑睡眠了，手机已自动断开", False),
                  "network": ("电脑的网络断了，手机已断开", True), "noNetwork": ("电脑没有连上局域网", True),
                  "port": ("没能显示二维码，端口被占用", True), "encryption": ("没能打开加密，二维码没有显示", True),
                  "something new": ("手机传输意外停止了", True)}
        for count, (reason, (title, problem)) in enumerate(titles.items(), 1):
            self.say({"op": "ended", "reason": reason})
            self.wait_for(lambda: view.phone.state == "ended")
            self.assertEqual((dialog.heading.get_text(), view.phone_state.get_text()), (title, title))
            self.assertTrue(dialog.advice.get_text() and dialog.advice.get_visible())
            self.assertEqual(view.phone_dot.has_css_class("warn"), problem, reason)
            self.assertTrue(view.phone_show.get_visible() and not view.phone_leave.get_visible())
            dialog.again.emit("clicked")
            self.started(count + 1)
            self.say(self.code(), {"op": "phone", "type": "iphone", "name": "iPhone"})
            self.wait_for(lambda: view.phone.linked)
        self.say({"op": "crash"})
        self.wait_for(lambda: view.phone.state == "ended")
        self.assertEqual(dialog.heading.get_text(), "手机传输意外停止了")
        dialog.close()
        self.assertEqual(view.phone_state.get_text(), "未连接，扫码就能互传文件")

    def test_missing_program(self):
        view = self.open()
        view.phone.command = [str(self.home / "missing")]
        view.phone_show.emit("clicked")
        dialog = view.phone_dialog
        self.assertEqual(dialog.heading.get_text(), "没能启动手机传输")
        self.assertTrue(dialog.again.get_visible())
        self.assertFalse(self.drop(view, self.file("a.pdf")))
        self.assertEqual(dialog.note.get_text(), "连接已经结束，文件没有发送。")

    def test_refused_files(self):
        view = self.open()
        dialog = self.connect(view)
        paths = [self.file(name) for name in ("a", "b", "c", "d", "e")]
        reasons = {"missing": "找不到「a」，或者没有权限读取。", "notFile": "「a」不是普通文件，不能发送。",
                   "tooLarge": "「a」有 7 B，超过单个文件 1 GB 的上限。", "tooMany": "一次最多给手机 100 个文件，「a」没有加进去。",
                   "other": "「a」没有加进去。"}
        for reason, text in reasons.items():
            self.drop(view, paths[0])
            self.say({"op": "rejected", "path": paths[0], "reason": reason})
            self.wait_for(lambda: dialog.note.get_text() == text)
        self.assertEqual(view.file_message.get_text(), reasons["other"])
        dialog.show_note("")
        self.drop(view, *paths)
        self.say(*[{"op": "rejected", "path": path, "reason": "notFile"} for path in paths[:2]])
        self.say(self.added("1", paths[2]), {"op": "rejected", "path": paths[3], "reason": "notFile"})
        self.wait_for(lambda: self.rows(view))
        self.assertFalse(dialog.note.get_visible())
        self.say(self.added("2", paths[4]))
        self.wait_for(dialog.note.get_visible)
        self.assertEqual(dialog.note.get_text(), "「a」不是普通文件，不能发送。另外还有 2 个文件没有加进去。")
        # A name that is not text cannot travel in a message.
        sent = len(self.heard("add"))
        self.assertTrue(view.phone.add([str(self.home / "bad\udcff.txt")]))
        self.assertEqual(dialog.note.get_text(), "「bad\ufffd.txt」没有加进去。")
        self.assertEqual(len(self.heard("add")), sent)

    def test_long_lists_keep_to_the_line_limit(self):
        view = self.open()
        self.connect(view)
        paths = [f"/{'长名称' * 60}/{index:03}" for index in range(400)]
        view.phone.add(paths)
        self.wait_for(lambda: sum(len(entry["paths"]) for entry in self.heard("add")) == 400)
        self.assertGreater(len(self.heard("add")), 1)
        self.assertLessEqual(max(entry["line"] for entry in self.heard("add")), 64 * 1024)
        self.assertEqual([path for entry in self.heard("add") for path in entry["paths"]], paths)

    def test_firewall_hint_names_the_port_in_use(self):
        view = self.open()
        dialog = self.show_code(view, port=24885)
        self.assertFalse(dialog.firewall.get_visible())
        self.home.joinpath("ufw.conf").write_text("# ENABLED=yes\nENABLED=no\n")
        self.say(self.code(24885))
        self.settle()
        self.assertFalse(dialog.firewall.get_visible())
        self.home.joinpath("ufw.conf").write_text("ENABLED=yes\nLOGLEVEL=low\n")
        self.say(self.code(24886))
        self.wait_for(lambda: dialog.firewall_command.get_text() == "sudo ufw allow 24886/tcp")
        self.assertNotIn("sudo ufw allow 24886/tcp", self.visible(dialog.window))
        dialog.fold.set_active(True)
        self.assertIn("sudo ufw allow 24886/tcp", self.visible(dialog.window))
        dialog.firewall_command.get_next_sibling().emit("clicked")
        self.wait_for(lambda: view.clip_text == "" and view.clipboard.get_content() is not None)
        text = []
        view.clipboard.read_text_async(None, lambda board, result: text.append(board.read_text_finish(result)))
        self.wait_for(lambda: text)
        self.assertEqual(text, ["sudo ufw allow 24886/tcp"])

    def test_phone_stays_while_the_pages_are_built_again(self):
        view = self.open()
        dialog = self.connect(view)
        path = self.file("a.pdf")
        self.drop(view, path)
        self.say(self.added("1", path))
        self.wait_for(lambda: self.rows(view))
        dialog.close()
        self.assertTrue(view.phone.linked)
        view.language.set_selected(2)
        self.wait_for(lambda: view.closed)
        new = self.app.get_windows()[0].deskskim_view
        self.addCleanup(new.close)
        self.assertIs(new.phone, view.phone)
        self.assertEqual(new.phone_state.get_text(), "Connected")
        self.assertEqual([name for name, _detail in self.rows(new)], ["a.pdf"])
        self.assertFalse([text for text in self.visible(new.phone_card) if CHINESE.search(text)])
        self.assertEqual(len(self.heard("run")), 1)
        new.phone_leave.emit("clicked")
        self.assertEqual(new.phone.state, "idle")

    def test_dialog_has_no_chinese_left(self):
        self.home.joinpath("language").write_text("en")
        self.home.joinpath("ufw.conf").write_text("ENABLED=yes")
        view = self.open()
        self.addCleanup(self.home.joinpath("language").write_text, "zh")
        dialog = self.show_code(view, encrypted=True)
        dialog.fold.set_active(True)
        self.assertFalse([text for text in self.visible(dialog.window) if CHINESE.search(text)])
        self.connect(view)
        self.assertFalse([text for text in self.visible(dialog.window) if CHINESE.search(text)])
        self.say({"op": "ended", "reason": "phone"})
        self.wait_for(dialog.again.get_visible)
        self.assertFalse([text for text in self.visible(dialog.window) if CHINESE.search(text)])

    def test_closing_the_window_ends_the_phone(self):
        view = self.open()
        self.connect(view)
        process = view.phone.service.process
        view.close()
        self.assertIsNotNone(process.poll())

    def test_program_that_hangs_is_stopped(self):
        view = self.open()
        self.home.joinpath("phone-hangs").touch()
        dialog = self.show_code(view)
        process = view.phone.service.process
        with patch.object(self.module.product_phone, "EXIT_SECONDS", 1):
            dialog.close()
            self.wait_for(lambda: view.phone.state == "idle")
            self.assertIsNone(process.poll())
            self.wait_for(lambda: process.poll() is not None)
            # Leaving does not wait for it either.
            self.show_code_again(view)
        process = view.phone.service.process
        begun = time.monotonic()
        view.close()
        self.assertLess(time.monotonic() - begun, 1)
        self.assertIsNotNone(process.poll())

    @unittest.skipUnless(os.environ.get("DESKSKIM_PHONE_PROGRAM"), "requires the phone service")
    def test_real_service(self):
        import http.client
        view = self.open()
        view.phone.command = [os.environ["DESKSKIM_PHONE_PROGRAM"], "--loopback"]
        path = self.file("report.pdf", "from the computer" * 1000)
        self.drop(view, path)
        self.wait_for(lambda: view.phone.code.rows and view.phone.rows)
        address, code = view.phone.code.address.split("/#")
        self.assertTrue(address.startswith("127.0.0.1:"))
        port = view.phone.code.port
        cookie = []

        def ask(method, target, body=None, **headers):
            """The browser of the phone, while the window goes on."""
            answers = []

            def run():
                connection = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                connection.request(method, target, body, {
                    "Origin": f"http://{address}", "User-Agent": "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X)",
                    **({"Cookie": cookie[0]} if cookie else {}), **headers})
                answer = connection.getresponse()
                if answer.getheader("Set-Cookie"):
                    cookie.append(answer.getheader("Set-Cookie").split(";")[0])
                answers.append((answer.status, answer.read()))
                connection.close()

            thread = threading.Thread(target=run)
            thread.start()
            self.wait_for(lambda: not thread.is_alive())
            return answers[0]

        claim = json.dumps({"code": code, "touch": True})
        self.assertEqual(ask("POST", "/api/claim?page=p&turn=1", claim, **{"Content-Type": "application/json"})[0], 204)
        self.wait_for(lambda: view.phone.linked)
        self.assertEqual(view.phone_type.get_text(), "iPhone")
        # The page went to the background and came back.
        self.assertEqual(ask("POST", "/api/presence?page=p&turn=2&state=hidden", "{}")[0], 204)
        self.wait_for(lambda: view.phone.away)
        self.assertEqual(view.phone_state.get_text(), "手机不在网页上")
        self.assertEqual(ask("GET", "/api/state?page=p&turn=3")[0], 200)
        self.wait_for(lambda: not view.phone.away)
        self.assertEqual(ask("GET", f"/api/files/{view.phone.rows[0].file}"), (200, Path(path).read_bytes()))
        self.wait_for(lambda: view.phone.rows[0].stage == "finished")
        status, _body = ask("POST", "/api/upload?key=k1&name=photo.jpg", b"from the phone" * 5000)
        self.assertIn(status, (200, 201, 204))
        self.wait_for(lambda: view.phone.rows[0].stage == "finished" and view.phone.rows[0].incoming)
        self.assertEqual(Path(view.phone.rows[0].path).read_bytes(), b"from the phone" * 5000)
        # Both are part of the usual records.
        self.wait_for(lambda: len(list((self.home / "file-sharing" / "history").iterdir())) == 2)
        view.close()
        with self.assertRaises(OSError):
            http.client.HTTPConnection("127.0.0.1", port, timeout=1).connect()


del WindowTests  # only the classes based on it have tests


if __name__ == "__main__":
    unittest.main()
