"""Check how the Omarchy login entry scopes certificates and endpoint paths."""

import configparser
import hashlib
import os
import sys
import tempfile
import unittest
import ssl
import socket
import subprocess
import threading
import shutil
from unittest.mock import patch
from pathlib import Path

import desk_client
from desk_client import DesktopNotReady, fingerprint, run, pairing_code, settings


class DeskClientTests(unittest.TestCase):
    def test_waynergy_maps_extended_windows_keys_to_evdev_meta(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            cert = root / "cert"
            cert.write_bytes(b"test identity")
            cfg = root / "waynergy"
            peer = {"host": "controller.local", "fingerprint": "ab" * 32}
            desk_client.write_waynergy_config(cfg, peer, cert)
            keymap = configparser.ConfigParser()
            keymap.read(cfg / "config.ini")
            self.assertEqual({int(scan, 0): int(code) for scan, code in keymap["raw-keymap"].items()},
                             {0x15B: 125, 0x15C: 126})
            self.assertEqual((cfg / "xkb_key_offset").read_text().strip(), "8")
            self.assertEqual((cfg / "tls/cert").read_bytes(), cert.read_bytes())

    def test_activity_is_scoped_to_connection_and_profile(self):
        with tempfile.TemporaryDirectory() as scratch, patch.object(desk_client, "HOME", Path(scratch)):
            desk_client.activity("connected", "Mac", "session-a")
            desk_client.activity("audio-start", "Mac", "session-a")
            desk_client.activity("disconnected", "Mac", "session-a")
            desk_client.activity("connected", "Other", "session-b")
            self.assertEqual(desk_client.activity(invocation="session-a", connection_only=True)[0][1:], ("disconnected", "Mac"))
            self.assertEqual(desk_client.activity(invocation="session-c", connection_only=True), [])
            self.assertEqual(len(desk_client.activity()), 4)

    @unittest.skipUnless(shutil.which("openssl"), "OpenSSL CLI required")
    def test_candidate_probe_does_not_persist_trust_or_exchange_input(self):
        with tempfile.TemporaryDirectory() as scratch, patch.object(desk_client, "HOME", Path(scratch)):
            tmp = Path(scratch)
            (tmp / "openssl.cnf").write_text("[req]\\ndistinguished_name=dn\\n[dn]\\n")
            def certificate(name):
                subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                                "-config", "openssl.cnf", "-subj", "/CN=" + name, "-keyout", name + ".key",
                                "-out", name + ".crt"], cwd=tmp, check=True, capture_output=True)
                pem = tmp / (name + ".pem")
                pem.write_bytes((tmp / (name + ".key")).read_bytes() + (tmp / (name + ".crt")).read_bytes())
                return pem
            server = certificate("controller")
            client = certificate("receiver")
            tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            tls.load_cert_chain(server)
            tls.load_verify_locations(cafile=str(tmp / "receiver.crt"))
            tls.verify_mode = ssl.CERT_REQUIRED
            observed = []
            names = []
            tls.sni_callback = lambda _sock, name, _ctx: names.append(name)
            with socket.socket() as listener:
                listener.bind(("127.0.0.1", 0))
                listener.listen()
                listener.settimeout(5)

                def serve():
                    raw, _ = listener.accept()
                    with tls.wrap_socket(raw, server_side=True) as conn:
                        observed.append((hashlib.sha256(conn.getpeercert(True)).hexdigest(), conn.recv(1)))

                thread = threading.Thread(target=serve, daemon=True)
                thread.start()
                with patch.object(desk_client, "identity", return_value=client):
                    peer = desk_client.pairing_candidate("127.0.0.1", listener.getsockname()[1], "receiver")
                thread.join(5)
            cert_digest = lambda name: hashlib.sha256(ssl.PEM_cert_to_DER_cert((tmp / (name + ".crt")).read_text())).hexdigest()
            self.assertEqual(peer["fingerprint"], cert_digest("controller"))
            self.assertEqual(observed, [(cert_digest("receiver"), b"")])
            self.assertEqual(names, ["receiver.pair.deskskim.invalid"])
            self.assertFalse((tmp / "peer.json").exists())

    @unittest.skipUnless(shutil.which("openssl"), "OpenSSL CLI required")
    def test_identity_change_is_seen_without_offering_an_identity(self):
        with tempfile.TemporaryDirectory() as scratch, patch.object(desk_client, "HOME", Path(scratch)):
            pem = desk_client.identity()
            own = hashlib.sha256(ssl.PEM_cert_to_DER_cert(pem.read_text()[pem.read_text().index("-----BEGIN CERT"):])).hexdigest()
            tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            tls.load_cert_chain(pem)
            tls.load_verify_locations(cafile=str(pem))
            tls.verify_mode = ssl.CERT_REQUIRED
            refused = []
            with socket.socket() as listener:
                listener.bind(("127.0.0.1", 0))
                listener.listen()

                def serve():
                    for _ in range(2):
                        raw, _address = listener.accept()
                        try:
                            tls.wrap_socket(raw, server_side=True).close()
                        except ssl.SSLError as error:
                            refused.append(error.reason)

                thread = threading.Thread(target=serve, daemon=True)
                thread.start()
                peer = {"host": "127.0.0.1", "port": listener.getsockname()[1], "fingerprint": own}
                self.assertFalse(desk_client.identity_changed(peer))
                self.assertTrue(desk_client.identity_changed(dict(peer, fingerprint="ab" * 32)))
                thread.join(5)
            self.assertEqual(refused, ["PEER_DID_NOT_RETURN_A_CERTIFICATE"] * 2)
            # No answer says nothing about the identity.
            self.assertFalse(desk_client.identity_changed(peer))

    def test_failed_handshakes_are_checked_before_blaming_the_identity(self):
        lines = "print('1.0: [ERROR] Pinned input TLS verification failed');" * 3
        peer = {"host": "controller", "port": 24881, "fingerprint": "ab" * 32}
        for changed, event in ((True, "identity-changed"), (False, None)):
            with tempfile.TemporaryDirectory() as scratch, patch.object(desk_client, "HOME", Path(scratch)), \
                    patch.dict(os.environ, INVOCATION_ID="session"), \
                    patch.object(desk_client, "identity_changed", return_value=changed) as check:
                desk_client.run_product_adapter([sys.executable, "-c", lines], dict(os.environ), peer)
                check.assert_called_once_with(peer)
                kinds = [kind for _at, kind, _host in desk_client.activity()]
                self.assertEqual(kinds, ["disconnected"] + ([event] if event else []))

    def test_product_profile_rejects_daily_port_and_has_own_paths(self):
        pin = "ab" * 32
        with patch.multiple(desk_client, SERVICE=desk_client.SERVICE, HOME=desk_client.HOME,
                            APP_ID=desk_client.APP_ID, PRODUCT=False):
            desk_client.select_product_profile()
            self.assertEqual(desk_client.SERVICE, "deskskim-product-omarchy.service")
            self.assertEqual(desk_client.HOME.name, "deskskim-product-omarchy")
            self.assertTrue(desk_client.APP_ID.endswith(".Omarchy.Product"))
            self.assertEqual(desk_client.profile_settings("test", 24881, "target", pin)["port"], 24881)
            with self.assertRaisesRegex(ValueError, "24881"):
                desk_client.profile_settings("test", 24800, "target", pin)

    def test_product_authorization_is_explicit_and_capture_needs_clipboard(self):
        env = {"DESKSKIM_ENABLE_REMOTE_LOCK": "1", "DESKSKIM_AUDIO_OUTPUT": "deskskim-old"}
        options = desk_client.receive_options({"capture": True, "ime": True})
        desk_client.receive_environment(options, env)
        self.assertEqual(env["DESKSKIM_ENABLE_REMOTE_LOCK"], "0")
        self.assertEqual(env["DESKSKIM_ENABLE_CAPTURE"], "0")
        self.assertEqual(env["DESKSKIM_ENABLE_CLIPBOARD"], "0")
        self.assertEqual(env["DESKSKIM_ENABLE_IME_TOGGLE"], "1")
        with patch("desk_client.managed_audio") as launch:
            self.assertIsNone(desk_client.prepare_audio(options, env, Path("/run/user/1000")))
            launch.assert_not_called()
        self.assertNotIn("DESKSKIM_AUDIO_OUTPUT", env)

    def test_file_reception_is_opt_in(self):
        env = {}
        desk_client.receive_environment(desk_client.receive_options({}), env)
        self.assertEqual(env["DESKSKIM_FILES"], "0")
        desk_client.receive_environment(desk_client.receive_options({"files": True}), env)
        self.assertEqual(env["DESKSKIM_FILES"], "1")
        with self.assertRaises(ValueError):
            desk_client.receive_options({"files": "true"})

    def test_audio_target_can_only_be_a_dedicated_sink(self):
        env = {}
        with self.assertRaisesRegex(ValueError, "PipeWire"):
            desk_client.receive_options({"microphone": True, "audio_target": "alsa_output.default"})
        options = desk_client.receive_options({"microphone": True, "audio_target": "deskskim-custom-audio"})
        with patch("desk_client.shutil.which", return_value="/usr/bin/pw-cat"), patch(
                "desk_client.pipewire_nodes", return_value={"deskskim-custom-audio": "Audio/Sink"}):
            self.assertIsNone(desk_client.prepare_audio(options, env, Path("/run/user/1000")))
        self.assertEqual(env["DESKSKIM_AUDIO_OUTPUT"], "deskskim-custom-audio")

    def test_product_rollback_leaves_old_service_and_pairing_files(self):
        with tempfile.TemporaryDirectory() as temp:
            config, data = Path(temp) / "config", Path(temp) / "data"
            unit_dir = config / "systemd/user"
            unit_dir.mkdir(parents=True)
            old_unit = unit_dir / "deskskim-omarchy.service"
            old_unit.touch()
            with patch.multiple(desk_client, CONFIG=config, DATA=data, SERVICE=desk_client.SERVICE,
                                HOME=desk_client.HOME, APP_ID=desk_client.APP_ID, PRODUCT=False), patch(
                                    "desk_client.call_user") as systemctl:
                desk_client.select_product_profile()
                unit = unit_dir / desk_client.SERVICE
                unit.touch()
                gui_unit = unit_dir / desk_client.PRODUCT_GUI_SERVICE
                gui_unit.touch()
                profile = desk_client.HOME / "peer.json"
                desk_client.write_private(profile, b"saved pairing")
                desk_client.rollback()
                self.assertTrue(old_unit.exists())
                self.assertTrue(profile.exists())
                self.assertFalse(unit.exists())
                self.assertFalse(gui_unit.exists())
                systemctl.assert_any_call("disable", "--now", "deskskim-product-omarchy.service",
                                          desk_client.PRODUCT_GUI_SERVICE, check=True)

    def test_preview_settings_and_login_service_have_independent_names(self):
        service = desk_client.SERVICE
        home = desk_client.HOME
        app_id = desk_client.APP_ID
        with patch.multiple(desk_client, SERVICE=service, HOME=home, APP_ID=app_id, PREVIEW=False):
            desk_client.select_preview_profile()
            self.assertEqual(desk_client.SERVICE, "deskskim-p3-omarchy.service")
            self.assertEqual(desk_client.HOME, home.with_name("deskskim-p3-omarchy"))
            self.assertEqual(desk_client.APP_ID, app_id + ".P3")
        self.assertEqual(desk_client.SERVICE, service)
        self.assertEqual(desk_client.HOME, home)

    def test_service_can_retry_before_wayland_is_ready(self):
        with patch("desk_client.os.geteuid", return_value=1000), patch.dict("desk_client.os.environ", {}, clear=True):
            with self.assertRaisesRegex(DesktopNotReady, "Wayland display unavailable"):
                run(Path("/test/adapter"))

    def test_validate_endpoint_and_fingerprint(self):
        pin = "ab" * 32
        row = settings(" 2001:db8::00 ", "24881", "target", "v2:sha256:" + pin.upper())
        self.assertEqual(row, {"host": "2001:db8::", "port": 24881, "name": "target", "fingerprint": pin})
        for unsafe in ("../secret", "-flag", "my/device", "fe80::1%../../secret"):
            with self.subTest(unsafe=unsafe), self.assertRaises(ValueError):
                settings(unsafe, 24881, "target", pin)

    def test_valid_sha256_formats_produce_same_pin(self):
        sha = bytes(range(32))
        self.assertEqual(fingerprint(sha.hex(":").upper()), sha.hex())
        self.assertEqual(fingerprint("SHA256:" + sha.hex()), sha.hex())
        with self.assertRaises(ValueError):
            fingerprint("11:" * 19 + "11")

    def test_matches_deskim_pairing_domain_and_roles(self):
        server = bytes(range(32))
        client = bytes(reversed(range(32)))
        code = hashlib.sha256(b"DeskSkim pairing v1" + server + client).hexdigest()[:12].upper()
        self.assertEqual(pairing_code(server.hex(), client.hex()), "-".join((code[:4], code[4:8], code[8:])))
        self.assertNotEqual(pairing_code(server.hex(), client.hex()), pairing_code(client.hex(), server.hex()))

    def test_folders_go_as_a_zip_that_keeps_links(self):
        import os
        import zipfile
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            app = root / "Sample.app"
            (app / "Contents" / "MacOS").mkdir(parents=True)
            (app / "Contents" / "Info.plist").write_text("<plist/>")
            os.symlink("Contents/Info.plist", app / "Current")
            archive = desk_client.pack_folder(app, root / "outgoing")
            self.assertEqual(archive.name, "Sample.app.zip")
            with zipfile.ZipFile(archive) as bundle:
                names = bundle.namelist()
                self.assertIn("Sample.app/Contents/Info.plist", names)
                self.assertIn("Sample.app/Contents/MacOS/", names)
                link = bundle.getinfo("Sample.app/Current")
                self.assertEqual(link.external_attr >> 16 & 0o170000, 0o120000)
                self.assertEqual(bundle.read(link), b"Contents/Info.plist")
            self.assertIsNone(desk_client.unsendable([archive]))
            self.assertEqual(desk_client.unsendable([app / "Current"])[1], ("Current",))
            large = root / "disk.img"
            with open(large, "wb") as handle:
                handle.truncate(desk_client.FILE_LIMIT + 1)
            self.assertEqual(desk_client.unsendable([large])[1], ("disk.img", desk_client.FILE_LIMIT + 1, desk_client.FILE_LIMIT))
            # Old archives go after two days.
            with patch.object(desk_client, "HOME", root):
                old = desk_client.pack_folder(app)
                fresh = desk_client.pack_folder(app)
                os.utime(old.parent, (0, 0))
                desk_client.clear_old_packages()
                self.assertFalse(old.parent.exists())
                self.assertTrue(fresh.exists())

    def test_receiving_volume_and_level_files(self):
        import os
        import time
        with tempfile.TemporaryDirectory() as scratch, patch.object(desk_client, "HOME", Path(scratch)):
            self.assertEqual(desk_client.audio_volume(), 100)
            self.assertEqual(desk_client.set_audio_volume(250), 200)
            self.assertEqual(desk_client.audio_volume(), 200)
            self.assertEqual(desk_client.received_level(), -1)
            desk_client.audio_activity_path().write_text("67")
            self.assertEqual(desk_client.received_level(), 67)
            now = time.time()
            os.utime(desk_client.audio_activity_path(), (now - 1, now - 1))
            self.assertEqual(desk_client.received_level(now), 0)
            self.assertEqual(desk_client.received_level(now + 5), -1)


if __name__ == "__main__":
    unittest.main()
