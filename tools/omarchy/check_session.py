"""Inspect the current Omarchy desktop session without exercising its capabilities."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
from urllib.parse import quote
from xml.etree import ElementTree


INTERFACES = ("InputCapture", "RemoteDesktop", "Clipboard", "GlobalShortcuts", "ScreenCast", "Screenshot")
TOOLS = {
    "desktop": ("hyprctl", "waynergy"),
    "clipboard": ("wl-copy", "wl-paste"),
    "screenshot": ("omarchy-capture-screenshot", "omasnap", "grim", "slurp"),
    "input_method": ("fcitx5", "fcitx5-remote", "doubao-dictate"),
    "audio": ("wpctl", "pw-cli", "pw-record", "pw-play"),
    "lock": ("omarchy-system-lock",),
}


def socket_status(path):
    try:
        mode = path.stat().st_mode
    except (FileNotFoundError, NotADirectoryError):
        return "missing"
    except OSError:
        return "unavailable"
    return "socket-present" if stat.S_ISSOCK(mode) else "not-a-socket"


def display_endpoints(env):
    runtime = env.get("XDG_RUNTIME_DIR", "")
    display = env.get("WAYLAND_DISPLAY")
    if env.get("WAYLAND_SOCKET"):
        # libwayland uses an inherited fd before WAYLAND_DISPLAY. Only examine
        # its metadata; a probe must not consume events or close the fd.
        wayland_source = "WAYLAND_SOCKET"
        try:
            mode = os.fstat(int(env["WAYLAND_SOCKET"])).st_mode
            wayland = "inherited-socket" if stat.S_ISSOCK(mode) else "not-a-socket"
        except (OSError, ValueError, OverflowError):
            wayland = "fd-unavailable"
    else:
        path = Path(display or "wayland-0")
        wayland_source = "WAYLAND_DISPLAY" if display else "wayland-default"
        if path.is_absolute():
            wayland = socket_status(path)
        elif os.path.isabs(runtime):
            wayland = socket_status(Path(runtime) / path)
        else:
            wayland = "runtime-dir-unavailable"
    xdisplay = env.get("DISPLAY", "")
    match = re.fullmatch(r"(?:unix)?:([0-9]+)(?:\.[0-9]+)?", xdisplay)
    x11 = "unset" if not xdisplay else "nonlocal-or-unrecognized"
    if match:
        x11 = socket_status(Path("/tmp/.X11-unix") / f"X{match[1]}")
    session = env.get("XDG_SESSION_TYPE")
    return {"declared_session": session if session in ("wayland", "x11", "tty") else "unknown",
            "hyprland_declared": "hyprland" in env.get("XDG_CURRENT_DESKTOP", "").lower().split(":"),
            "wayland_source": wayland_source, "wayland": wayland, "x11": x11}


def local_bus_address(env):
    address = env.get("DBUS_SESSION_BUS_ADDRESS")
    if address:
        # A fallback transport can trigger autolaunch or reach a remote bus.
        # Accept a single local Unix address and optional standard bus GUID.
        if re.fullmatch(r"unix:(?:path|abstract)=[^;,]+(?:,guid=[0-9a-fA-F]{32})?", address):
            return address
        return None
    runtime = env.get("XDG_RUNTIME_DIR", "")
    if os.path.isabs(runtime):
        path = Path(runtime) / "bus"
        if socket_status(path) == "socket-present":
            return "unix:path=" + quote(str(path), safe="/")
    return None


def portal_interfaces(env):
    unavailable = {"status": "unavailable", "interfaces": {key: None for key in INTERFACES}}
    address = local_bus_address(env)
    if not address:
        return {**unavailable, "reason": "local-session-bus-unavailable"}
    gdbus = shutil.which("gdbus")
    if not gdbus:
        return {**unavailable, "reason": "gdbus-missing"}
    try:
        owner = subprocess.run(
            [gdbus, "call", "--address", address, "--dest", "org.freedesktop.DBus",
             "--object-path", "/org/freedesktop/DBus", "--method", "org.freedesktop.DBus.GetNameOwner",
             "org.freedesktop.portal.Desktop"],
            capture_output=True, text=True, timeout=3, check=False,
        )
        if owner.returncode:
            reason = "no-running-portal" if "NameHasNoOwner" in owner.stderr else "bus-query-failed"
            return {**unavailable, "reason": reason}
        unique = re.fullmatch(r"\('(:[0-9]+\.[0-9]+)',\)", owner.stdout.strip())
        if not unique:
            return {**unavailable, "reason": "unrecognized-owner-response"}
        # Only the current unique owner can answer. A portal that exits between
        # these calls stays stopped; a well-known destination could activate it.
        reply = subprocess.run(
            [gdbus, "introspect", "--address", address, "--dest", unique[1],
             "--object-path", "/org/freedesktop/portal/desktop", "--xml"],
            capture_output=True, text=True, timeout=3, check=False,
        )
        if reply.returncode:
            return {**unavailable, "reason": "introspection-failed"}
        root = ElementTree.fromstring(reply.stdout)
        if root.tag != "node":
            return {**unavailable, "reason": "invalid-introspection-response"}
        names = {node.get("name") for node in root.findall("interface")}
    except (OSError, subprocess.TimeoutExpired, UnicodeError, ElementTree.ParseError):
        return {**unavailable, "reason": "probe-failed-or-timed-out"}
    return {"status": "inspected", "interfaces": {
        key: f"org.freedesktop.portal.{key}" in names for key in INTERFACES
    }}


def uinput_access(path=Path("/dev/uinput")):
    try:
        mode = path.stat().st_mode
    except FileNotFoundError:
        return "missing"
    except OSError:
        return "stat-unavailable"
    if not stat.S_ISCHR(mode):
        return "not-a-character-device"
    return "write-access-reported" if os.access(path, os.W_OK) else "no-write-access"


def main():
    parser = argparse.ArgumentParser(
        description="只读核对当前 Omarchy 图形端点、已运行的 portal、命令与 uinput 访问条件，输出脱敏 JSON。",
        epilog="在目标用户的桌面终端执行 python3 tools/omarchy/check_session.py。"
               "不启动服务，不打开输入设备、剪贴板或麦克风。退出 0 表示完成检查，能力缺失见 JSON；"
               "非 Linux 返回 2。portal 接口 true/false 表示已检查且公布/未公布，null 表示无法检查。",
    )
    parser.parse_args()
    if not sys.platform.startswith("linux"):
        print(json.dumps({"status": "unsupported-platform", "requires": "Linux"}))
        return 2
    report = {
        "schema_version": 1,
        "display": display_endpoints(os.environ),
        "portal": portal_interfaces(os.environ),
        "tools_on_path": {group: {tool: bool(shutil.which(tool)) for tool in tools} for group, tools in TOOLS.items()},
        "uinput": uinput_access(),
        "limits": [
            "Socket metadata does not establish compositor responsiveness or a logged-in desktop.",
            "An exported portal interface does not prove permission, backend support or an active session.",
            "Executables on PATH and device access bits do not prove input injection or global hotkeys.",
            "Clipboard MIME/data, microphone routing, real key presses, persistence after login and application behavior were not tested.",
        ],
    }
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
