"""Local tests for the read-only Omarchy diagnostic; no desktop services are started."""

import contextlib
import io
import json
import socket
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

import check_session as diag


class SessionDiagnosticTests(unittest.TestCase):
    bus = {"DBUS_SESSION_BUS_ADDRESS": "unix:abstract=private-session-token"}

    def test_socket_and_inherited_fd_are_only_inspected(self):
        name = "private-compositor"
        with socket.socket(socket.AF_UNIX) as sock:
            env = {"WAYLAND_DISPLAY": f"/tmp/{name}", "DISPLAY": "private-machine:10", "XDG_SESSION_TYPE": "wayland"}
            # Simulate a compositor socket inode without binding or listening.
            with patch.object(diag.Path, "stat", return_value=Mock(st_mode=stat.S_IFSOCK)):
                display = diag.display_endpoints(env)
            self.assertEqual(display["wayland"], "socket-present")
            self.assertEqual(display["x11"], "nonlocal-or-unrecognized")
            self.assertNotIn(name, str(display))
            env["WAYLAND_SOCKET"] = str(sock.fileno())
            self.assertEqual(diag.display_endpoints(env)["wayland"], "inherited-socket")
            sock.getsockname()

    def test_absent_socket_and_invalid_inherited_fd(self):
        with tempfile.TemporaryDirectory() as directory:
            env = {"XDG_RUNTIME_DIR": directory, "XDG_SESSION_TYPE": "private-session"}
            display = diag.display_endpoints(env)
            self.assertEqual(display["wayland"], "missing")
            self.assertEqual(display["declared_session"], "unknown")
            env["WAYLAND_SOCKET"] = "-1"
            self.assertEqual(diag.display_endpoints(env)["wayland"], "fd-unavailable")

    @patch.object(diag.subprocess, "run")
    def test_unsafe_or_missing_session_bus_never_probes(self, run):
        for address in ("autolaunch:", "tcp:host=example", "unix:path=/tmp/a;autolaunch:"):
            result = diag.portal_interfaces({"DBUS_SESSION_BUS_ADDRESS": address})
            self.assertEqual(result["reason"], "local-session-bus-unavailable")
        run.assert_not_called()

    @patch.object(diag.shutil, "which", return_value="/bin/gdbus")
    @patch.object(diag.subprocess, "run")
    def test_absent_owner_is_not_activated(self, run, which):
        run.return_value = subprocess.CompletedProcess([], 1, "", "org.freedesktop.DBus.Error.NameHasNoOwner")
        result = diag.portal_interfaces(self.bus)
        self.assertEqual(result["reason"], "no-running-portal")
        self.assertTrue(all(value is None for value in result["interfaces"].values()))
        self.assertEqual(run.call_count, 1)
        self.assertIn("org.freedesktop.DBus.GetNameOwner", run.call_args.args[0])

    @patch.object(diag.shutil, "which", return_value="/bin/gdbus")
    @patch.object(diag.subprocess, "run")
    def test_only_live_owner_is_introspected_and_only_root_interfaces_count(self, run, which):
        xml = ('<node><interface name="org.freedesktop.portal.InputCapture"/>'
               '<node name="private-token"><interface name="org.freedesktop.portal.Clipboard"/></node></node>')
        run.side_effect = [subprocess.CompletedProcess([], 0, "(':1.98765',)\n", ""),
                           subprocess.CompletedProcess([], 0, xml, "")]
        result = diag.portal_interfaces(self.bus)
        self.assertEqual(result["status"], "inspected")
        self.assertIs(result["interfaces"]["InputCapture"], True)
        self.assertIs(result["interfaces"]["Clipboard"], False)
        args = run.call_args_list[1].args[0]
        self.assertEqual(args[args.index("--dest") + 1], ":1.98765")
        self.assertNotIn("private", str(result))
        self.assertNotIn("98765", str(result))

    @patch.object(diag.shutil, "which", return_value="/bin/gdbus")
    @patch.object(diag.subprocess, "run", side_effect=subprocess.TimeoutExpired("private", 3))
    def test_timeout_is_unknown_and_redacted(self, run, which):
        result = diag.portal_interfaces(self.bus)
        self.assertEqual(result["status"], "unavailable")
        self.assertNotIn("private", str(result))

    def test_uinput_only_uses_metadata_and_access(self):
        device = Mock()
        device.stat.return_value.st_mode = stat.S_IFCHR
        with patch.object(diag.os, "access", return_value=True):
            self.assertEqual(diag.uinput_access(device), "write-access-reported")
        with patch.object(diag.os, "access", return_value=False):
            self.assertEqual(diag.uinput_access(device), "no-write-access")
        device.stat.return_value.st_mode = stat.S_IFREG
        self.assertEqual(diag.uinput_access(device), "not-a-character-device")
        device.open.assert_not_called()

    def test_linux_entry_does_not_emit_environment_values_or_tool_paths(self):
        stdout = io.StringIO()
        with (patch.object(diag.sys, "platform", "linux"), patch.object(diag.sys, "argv", ["diagnostic"]),
              patch.dict(diag.os.environ, {"DISPLAY": "private-host:2", "USER": "private-name"}, clear=True),
              patch.object(diag.shutil, "which", return_value="/private-name/bin/tool"),
              patch.object(diag.subprocess, "run") as run, contextlib.redirect_stdout(stdout)):
            self.assertEqual(diag.main(), 0)
        self.assertNotIn("private", stdout.getvalue())
        result = json.loads(stdout.getvalue())
        self.assertIs(result["tools_on_path"]["audio"]["pw-record"], True)
        self.assertEqual(result["portal"]["status"], "unavailable")
        run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
