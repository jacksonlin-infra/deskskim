#!/usr/bin/env python3
"""Operate the DeskSkim input adapter in a Hyprland user session."""

import argparse
import contextlib
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import socket
import ssl
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import uuid
import zipfile

import product_discovery
from check_session import display_endpoints, uinput_access

SERVICE = "deskskim-omarchy.service"
APP_ID = "io.github.jacksonlin_infra.DeskSkim.Omarchy"
CONFIG = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
DATA = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share")
HOME = CONFIG / "deskskim-omarchy"
PREVIEW = False
PRODUCT = False
PRODUCT_GUI_SERVICE = "deskskim-product-omarchy-ui.service"
PRODUCT_VERSION = "0.3.0"
PRODUCT_PORT = 24881
VIRTUAL_SINK = "deskskim-product-audio"
VIRTUAL_SOURCE = "deskskim-product-mic"
PROGRAMS = "programs"
# Seconds without a connection before looking for the controller at another address. The last one repeats.
RECOVERY_WAITS = 10, 30, 60, 120, 300
RETURN_STATES = {"connecting", "standby", "playing", "controller-too-old", "controller-cannot-play", "unsupported",
                 "no-permission", "failed", "disconnected"}
SINK_NAME = re.compile(r"deskskim[-a-zA-Z0-9_.]{1,80}")


def select_preview_profile():
    global SERVICE, APP_ID, HOME, PREVIEW
    SERVICE = "deskskim-p3-omarchy.service"
    APP_ID = "io.github.jacksonlin_infra.DeskSkim.Omarchy.P3"
    HOME = CONFIG / "deskskim-p3-omarchy"
    PREVIEW = True


def select_product_profile():
    global SERVICE, APP_ID, HOME, PRODUCT
    SERVICE = "deskskim-product-omarchy.service"
    APP_ID = "io.github.jacksonlin_infra.DeskSkim.Omarchy.Product"
    HOME = CONFIG / "deskskim-product-omarchy"
    PRODUCT = True


def fingerprint(text):
    text = text.strip().removeprefix("v2:sha256:").removeprefix("SHA256:").replace(":", "")
    if not re.fullmatch(r"[0-9a-fA-F]{64}", text):
        raise ValueError("Enter the full SHA-256 fingerprint shown on the primary device.")
    return text.lower()


def pairing_code(server, client):
    raw = b"DeskSkim pairing v1" + bytes.fromhex(server) + bytes.fromhex(client)
    code = hashlib.sha256(raw).hexdigest()[:12].upper()
    return "-".join(code[index:index + 4] for index in (0, 4, 8))


def settings(host, port, name, pin):
    host, name = host.strip().lower(), name.strip()
    try:
        host = str(ipaddress.ip_address(host))
    except ValueError:
        if not re.fullmatch(r"(?=.{1,253}\Z)(?:(?!-)[a-z0-9-]{1,63}(?<!-)\.)*(?!-)[a-z0-9-]{1,63}(?<!-)", host):
            raise ValueError("Enter a hostname or IP address for the primary device.") from None
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,62}", name):
        raise ValueError("Use a screen name with letters, numbers, dots, underscores or hyphens.")
    try:
        port = int(port)
    except ValueError:
        raise ValueError("Enter a port from 1 to 65535.") from None
    if not 1 <= port <= 65535:
        raise ValueError("Enter a port from 1 to 65535.")
    return {"host": host, "port": port, "name": name, "fingerprint": fingerprint(pin)}


@contextlib.contextmanager
def pairing_connection(peer):
    """Shows the controller the identity of this computer, and gives the fingerprint of the certificate that it shows."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    context.load_cert_chain(identity())
    with socket.create_connection((peer["host"], peer["port"]), timeout=5) as raw:
        with context.wrap_socket(raw, server_hostname=peer["name"] + ".pair.deskskim.invalid") as probe:
            certificate = probe.getpeercert(binary_form=True)
            if not certificate:
                raise ValueError("未能取得主控身份。")
            yield probe, hashlib.sha256(certificate).hexdigest()


def pairing_candidate(host, port, name):
    # This connection only reads the proposed identity. User approval and the
    # pinned input adapter are both required before any input can be accepted.
    peer = profile_settings(host, port, name, "00" * 32)
    with pairing_connection(peer) as (probe, peer["fingerprint"]):
        # Give the controller time to process the client certificate and
        # present the matching code before closing this identity-only probe.
        probe.settimeout(2)
        try:
            probe.unwrap().close()
        except OSError:
            pass
    return peer


def controller_accepts(peer):
    """Whether the paired controller still accepts this computer. It speaks first to one that it trusts, and hangs up on others."""
    try:
        with pairing_connection(peer) as (probe, shown):
            probe.settimeout(2)
            return shown == peer["fingerprint"] and bool(probe.recv(1))
    except OSError:
        return False


def shown_fingerprint(host, port):
    """The certificate that is shown there, or nothing. Only looks, and offers no identity."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    try:
        with socket.create_connection((host, port), timeout=3) as raw:
            with context.wrap_socket(raw) as probe:
                certificate = probe.getpeercert(binary_form=True)
    except OSError:
        return ""
    return hashlib.sha256(certificate).hexdigest() if certificate else ""


def identity_changed(peer):
    """Whether the controller now shows another certificate than the paired one."""
    return shown_fingerprint(peer["host"], peer["port"]) not in ("", peer["fingerprint"])


def is_address(host):
    try:
        return bool(ipaddress.ip_address(host))
    except ValueError:
        return False


def moved_controller(peer, chosen, refused, stopped):
    """Another address at which the paired controller proves its identity, or None. `refused` collects the impostors."""
    port, paired = peer["port"], peer["fingerprint"]
    if shown_fingerprint(peer["host"], port) == paired:
        return None  # It is there, and has another reason not to accept the connection.
    # A name that was replaced by an address for a while may work again.
    if chosen != peer["host"] and shown_fingerprint(chosen, port) == paired:
        return chosen
    address = product_discovery.find_address(product_discovery.identity_of(paired), port, peer["host"],
                                             {peer["host"], *refused}, stopped)
    if not address:
        refused.clear()  # Everyone had a chance. The next search asks them all again.
    elif shown_fingerprint(address, port) == paired:
        return address
    else:
        refused.add(address)
    return None


def use_address(configured, address):
    """Save where the controller is for the next start. False when the settings changed in the meantime."""
    saved = load_settings()
    if any(saved.get(key) != configured[key] for key in ("host", "port", "fingerprint")):
        return False
    if is_address(configured["host"]):
        # Another name may be waiting for the next start.
        write_private(HOME / "peer.json", json.dumps({**saved, "host": address}).encode())
    elif address != configured["host"]:
        # The name stays, and is tried first again after the next connection.
        write_private(HOME / "found-address.json", json.dumps({"host": configured["host"], "address": address}).encode())
    return True


def found_address(configured):
    """An address found for the saved name, for one start."""
    path = HOME / "found-address.json"
    try:
        found = json.loads(path.read_text())
        path.unlink()
        return str(ipaddress.ip_address(found["address"])) if found["host"] == configured["host"] else None
    except (OSError, ValueError, KeyError, TypeError):
        return None


def write_private(path, data):
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        tmp = Path(file.name)
        try:
            file.write(data)
            file.close()
            tmp.replace(path)
        finally:
            tmp.unlink(missing_ok=True)


def load_settings():
    path = HOME / "peer.json"
    if not path.is_file():
        return {}
    saved = json.loads(path.read_text())
    return profile_settings(saved["host"], saved["port"], saved["name"], saved["fingerprint"])


def profile_settings(host, port, name, pin):
    peer = settings(host, port, name, pin)
    if PRODUCT and peer["port"] != PRODUCT_PORT:
        raise ValueError("DeskSkim 使用端口 24881。")
    return peer


def receive_options(value=None):
    value = {} if value is None else value
    if not isinstance(value, dict):
        raise ValueError("设备授权格式无效。")
    result = {}
    for name in ("clipboard", "capture", "lock", "ime", "voice", "microphone", "return_audio", "files"):
        enabled = value.get(name, False)
        if not isinstance(enabled, bool):
            raise ValueError("设备授权格式无效。")
        result[name] = enabled
    result["capture"] = result["clipboard"] and result["capture"]
    target = value.get("audio_target", "")
    if not isinstance(target, str) or (target and not SINK_NAME.fullmatch(target)):
        raise ValueError("选择一个 DeskSkim 专用 PipeWire 输出。")
    result["audio_target"] = target
    return result


def load_options():
    path = HOME / "permissions.json"
    return receive_options(json.loads(path.read_text()) if path.is_file() else None)


def core_settings(options, peer):
    """What a running connection was started with. The file policy is read for every request instead."""
    return {"name": peer.get("name", ""), **{key: value for key, value in options.items() if key != "files"}}


def active_settings():
    try:
        value = json.loads((HOME / "active-settings.json").read_text())
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def pipewire_nodes(env=None):
    try:
        dump = subprocess.run(["pw-dump"], capture_output=True, check=True, timeout=2, env=env)
        objects = json.loads(dump.stdout)
        return {props["node.name"]: props.get("media.class") for node in objects
                if node.get("type") == "PipeWire:Interface:Node"
                and (props := node.get("info", {}).get("props", {})).get("node.name")}
    except (ValueError, OSError, subprocess.SubprocessError):
        return {}


def audio_targets():
    return sorted(name for name, kind in pipewire_nodes().items() if kind == "Audio/Sink"
                  and SINK_NAME.fullmatch(name) and name != VIRTUAL_SINK)


def managed_audio(env):
    capture = {"node.name": VIRTUAL_SINK, "node.description": "DeskSkim Output",
               "media.class": "Audio/Sink", "audio.position": ["MONO"], "priority.session": 0}
    playback = {"node.name": VIRTUAL_SOURCE, "node.description": "DeskSkim Microphone",
                "media.class": "Audio/Source", "audio.position": ["MONO"], "priority.session": 0}
    # Before PipeWire 1.4 pw-loopback lists --channel-map in its help, but only takes -m.
    return subprocess.Popen([
        "pw-loopback", "--name", "deskskim", "--channels", "1", "-m", "[ MONO ]",
        "--latency", "20", "--capture-props", json.dumps(capture), "--playback-props", json.dumps(playback),
    ], env=env, stdin=subprocess.DEVNULL)


def prepare_audio(options, env, graphical_runtime):
    env.pop("DESKSKIM_AUDIO_OUTPUT", None)
    if not options["microphone"]:
        return None
    env.setdefault("PIPEWIRE_RUNTIME_DIR", str(graphical_runtime))
    if not shutil.which("pw-cat"):
        print("DeskSkim: PipeWire playback unavailable; audio reception disabled.", file=sys.stderr)
        return None
    target = options["audio_target"]
    if target:
        if pipewire_nodes(env).get(target) == "Audio/Sink":
            env["DESKSKIM_AUDIO_OUTPUT"] = target
        else:
            print("DeskSkim: configured PipeWire target missing; audio reception disabled.", file=sys.stderr)
        return None
    nodes = pipewire_nodes(env)
    if VIRTUAL_SINK in nodes or VIRTUAL_SOURCE in nodes:
        print("DeskSkim: audio node names already in use; audio reception disabled.", file=sys.stderr)
        return None
    try:
        loopback = managed_audio(env)
    except OSError:
        print("DeskSkim: cannot create the virtual input; audio reception disabled.", file=sys.stderr)
        return None
    ready = False
    try:
        deadline = time.monotonic() + 4
        while loopback.poll() is None and time.monotonic() < deadline:
            nodes = pipewire_nodes(env)
            if nodes.get(VIRTUAL_SINK) == "Audio/Sink" and nodes.get(VIRTUAL_SOURCE) == "Audio/Source":
                env["DESKSKIM_AUDIO_OUTPUT"] = VIRTUAL_SINK
                ready = True
                return loopback
            time.sleep(0.1)
    finally:
        if not ready:
            stop_audio(loopback)
    print("DeskSkim: PipeWire virtual input unavailable; audio reception disabled.", file=sys.stderr)
    return None


def stop_audio(loopback):
    if loopback is None or loopback.poll() is not None:
        return
    try:
        loopback.terminate()
        loopback.wait(timeout=2)
    except subprocess.TimeoutExpired:
        loopback.kill()
        loopback.wait()


# Matches deskskim::peer::fileLimit; both ends check it.
FILE_LIMIT = 1024 ** 3
MAX_AUDIO_VOLUME = 200


def outgoing_directory():
    return HOME / "file-sharing" / "outgoing"


def clear_old_packages(now=None, days=2):
    limit = (now or time.time()) - days * 86400
    folder = outgoing_directory()
    if not folder.is_dir():
        return
    for entry in folder.iterdir():
        if entry.is_dir() and not entry.is_symlink() and entry.stat().st_mtime < limit:
            shutil.rmtree(entry, ignore_errors=True)


def pack_folder(folder, outgoing=None):
    """Compress a folder into outgoing/<id>/<name>.zip, keeping links as links, and return the archive."""
    folder = Path(folder)
    if not folder.is_dir() or folder.is_symlink():
        raise OSError(f"{folder} is not a folder")
    directory = Path(outgoing or outgoing_directory()) / uuid.uuid4().hex[:12]
    directory.mkdir(parents=True, mode=0o700)
    archive = directory / f"{folder.name}.zip"
    try:
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, allowZip64=True) as bundle:
            bundle.write(folder, folder.name)
            for root, directories, files in os.walk(folder):
                for name in sorted(directories) + sorted(files):
                    path = Path(root) / name
                    inside = str(Path(folder.name) / path.relative_to(folder))
                    if path.is_symlink():
                        entry = zipfile.ZipInfo(inside)
                        entry.create_system = 3
                        entry.external_attr = (0o120777 << 16)
                        bundle.writestr(entry, os.readlink(path))
                        if name in directories:
                            directories.remove(name)
                    else:
                        bundle.write(path, inside)
    except Exception:
        shutil.rmtree(directory, ignore_errors=True)
        raise
    return archive


def unsendable(paths):
    """Return (message, arguments) for the first path that cannot be sent, or None."""
    for path in map(Path, paths):
        if path.is_symlink() or not path.is_file():
            return "「%1」不是普通文件，不能发送。", (path.name,)
        size = path.stat().st_size
        if size > FILE_LIMIT:
            return "「%1」有 %2，超过单个文件 %3 的上限。", (path.name, size, FILE_LIMIT)
    return None


def audio_volume_path():
    return HOME / "audio-volume"


def audio_activity_path():
    return HOME / "audio-active"


def audio_volume():
    try:
        value = int(audio_volume_path().read_text().strip())
    except (OSError, ValueError):
        return 100
    return min(max(value, 0), MAX_AUDIO_VOLUME)


def set_audio_volume(value):
    value = min(max(int(value), 0), MAX_AUDIO_VOLUME)
    path = audio_volume_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    scratch = path.with_name(path.name + ".tmp")
    scratch.write_text(str(value))
    os.replace(scratch, path)
    return value


def received_level(now=None):
    """-1 when nothing arrives, 0 for silence, else the receiver's last 0-100 level."""
    path = audio_activity_path()
    try:
        age = (now or time.time()) - path.stat().st_mtime
        if age > 2.2:
            return -1
        if age >= 0.4:
            return 0
        return min(max(int(path.read_text().strip() or 0), 0), 100)
    except (OSError, ValueError):
        return -1


def return_state_path():
    return HOME / "return-state"


def return_state():
    """How playing the sound of this computer on the controller goes, as the running service last heard it."""
    try:
        state = return_state_path().read_text().strip()
    except (OSError, ValueError):
        return ""
    return state if state in RETURN_STATES else ""


def receive_environment(options, env):
    env["DESKSKIM_PEER_SOCKET"] = str(HOME / "desktop-peer.sock")
    env["DESKSKIM_PEER_DIR"] = str(HOME / "file-sharing")
    for setting, variable in {
        "files": "DESKSKIM_FILES",
        "clipboard": "DESKSKIM_ENABLE_CLIPBOARD",
        "capture": "DESKSKIM_ENABLE_CAPTURE",
        "lock": "DESKSKIM_ENABLE_REMOTE_LOCK",
        "ime": "DESKSKIM_ENABLE_IME_TOGGLE",
        "voice": "DESKSKIM_ENABLE_OMARCHY_DOUBAO",
        "return_audio": "DESKSKIM_RETURN_AUDIO",
    }.items():
        env[variable] = "1" if options.get(setting) else "0"


def call_user(*args, **kwargs):
    return subprocess.run(["systemctl", "--user", *args], timeout=10, **kwargs)


def activity(event=None, device="", invocation="", connection_only=False, days=14):
    path = HOME / "activity.sqlite3"
    if not path.exists() and event is None:
        return []
    HOME.mkdir(mode=0o700, parents=True, exist_ok=True)
    now = int(time.time())
    try:
        db = sqlite3.connect(path, timeout=0.4)
        try:
            with db:
                db.execute("CREATE TABLE IF NOT EXISTS events (at INTEGER, kind TEXT, device TEXT, session TEXT)")
                if event is not None:
                    db.execute("INSERT INTO events VALUES (?, ?, ?, ?)", (now, event, device, invocation))
                    db.execute("DELETE FROM events WHERE at < ? OR rowid <= (SELECT MAX(rowid) - 500 FROM events)",
                               (now - 14 * 86400,))
                    return []
                if connection_only:
                    return db.execute("SELECT at,kind,device FROM events WHERE session=? "
                                      "AND kind IN ('connected','disconnected','identity-changed') ORDER BY rowid DESC LIMIT 1",
                                      (invocation,)).fetchall()
                return db.execute("SELECT at,kind,device FROM events WHERE at>=? ORDER BY rowid DESC LIMIT 500",
                                  (now - days * 86400,)).fetchall()
        finally:
            db.close()
    except sqlite3.Error:
        return []


def serve_desktop_peer(listener, executable, environment, ready, stop):
    """Run the consent dialogs in the login session while Waynergy keeps its read-only sandbox."""
    import socket
    import select

    listener.settimeout(0.25)
    while not stop.is_set():
        try:
            conn, _ = listener.accept()
        except socket.timeout:
            continue
        except OSError:
            return
        with conn, conn.makefile("rb", buffering=0) as stream:
            child = None
            try:
                first = json.loads(stream.readline(8192))
                if (not isinstance(first, dict) or first.get("op") != "init" or first.get("host") is not False
                        or first.get("address") != ready["host"] or first.get("port") != ready["port"]
                        or first.get("pin") != ready["fingerprint"]
                        or any(not re.fullmatch(r"[0-9a-f]{64}", first.get(key, "")) for key in ("controlKey", "dataKey"))):
                    continue
                first["cert"] = str(HOME / "identity.pem")
                child = subprocess.Popen([str(executable), "--desktop-peer"], stdin=subprocess.PIPE,
                                         stdout=subprocess.DEVNULL, env=environment)
                child.stdin.write(json.dumps(first).encode() + b"\n")
                child.stdin.flush()
                # Every connection belongs to one authenticated input generation.
                while not stop.is_set() and child.poll() is None:
                    if not select.select([conn], [], [], 0.25)[0]:
                        continue
                    line = stream.readline(8192)
                    if not line:
                        break
            except (OSError, ValueError, TypeError):
                pass
            finally:
                if child:
                    try:
                        child.stdin.close()
                    except BrokenPipeError:
                        pass
                    try:
                        child.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        child.kill()
                        child.wait()


class Link:
    """What the adapter said about its connection, for the thread that looks for a controller at a new address."""

    def __init__(self):
        self.connected = self.changed = False
        self.since = time.monotonic()
        self.over = threading.Event()

    def note(self, connected):
        self.connected, self.since = connected, time.monotonic()


def follow_controller(link, peer, configured, leave):
    """Until the adapter ends: when the paired controller has a new address, save it and start again with it."""
    searches, refused = 0, set()
    while not link.over.wait(0.5):
        if link.connected or link.changed:
            searches = 0
            refused.clear()
            link.since = time.monotonic()
            continue
        since = link.since
        if time.monotonic() - since < RECOVERY_WAITS[min(searches, len(RECOVERY_WAITS) - 1)]:
            continue
        searches += 1
        address = moved_controller(peer, configured["host"], refused, link.over)
        if link.over.is_set() or link.connected or link.changed or link.since != since:
            continue
        if address and use_address(configured, address):
            leave()
            return
        link.since = time.monotonic()


def run_product_adapter(command, env, peer, configured=None):
    configured = configured or peer
    host = configured["host"]
    link, moved = Link(), threading.Event()
    kinds = {"DeskSkim event: " + kind: kind for kind in ("connected", "disconnected", "audio-start", "audio-stop")}
    returning = "DeskSkim event: return-"
    with contextlib.suppress(OSError):  # only shown, so it never keeps the connection from working
        return_state_path().unlink(missing_ok=True)
    invocation = os.environ.get("INVOCATION_ID", "")
    with subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as child:
        def leave():
            moved.set()
            child.terminate()

        follower = threading.Thread(target=follow_controller, args=(link, peer, configured, leave), daemon=True)
        follower.start()
        checked = None
        for line in child.stdout:
            text = line.decode("utf-8", errors="replace").strip()
            kind = kinds.get(text)
            if kind:
                activity(kind, host, invocation)
                link.changed = link.changed and kind != "connected"
                if kind in ("connected", "disconnected"):
                    link.note(kind == "connected")
            # The programs run in a sandbox that cannot write this file.
            elif text.startswith(returning) and text.removeprefix(returning) in RETURN_STATES:
                with contextlib.suppress(OSError):
                    write_private(return_state_path(), text.removeprefix(returning).encode())
            # The adapter reports every failed handshake like this, so look before blaming the identity.
            elif not link.changed and text.endswith("Pinned input TLS verification failed") and (
                    checked is None or time.monotonic() - checked > 10):
                checked = time.monotonic()
                link.changed = identity_changed(peer)
                if link.changed:
                    activity("identity-changed", host, invocation)
            sys.stderr.buffer.write(line)
            sys.stderr.buffer.flush()
        code = child.wait()
        link.over.set()
        follower.join(timeout=5)
    activity("disconnected", host, invocation)
    # The service starts again, now with the new address.
    return os.EX_TEMPFAIL if moved.is_set() else code


def identity():
    cert = HOME / "identity.pem"
    if not cert.is_file():
        HOME.mkdir(mode=0o700, parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=HOME) as scratch:
            key, pem = Path(scratch) / "key", Path(scratch) / "cert"
            subprocess.run(
                ["openssl", "req", "-new", "-x509", "-newkey", "rsa:3072", "-nodes", "-days", "365",
                 "-subj", "/CN=DeskSkim Omarchy", "-keyout", key, "-out", pem],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            write_private(cert, key.read_bytes() + pem.read_bytes())
    return cert


def reset_identity():
    """Forget the controller and make a new certificate, so both sides have to pair again."""
    call_user("stop", SERVICE, check=True)
    for name in ("peer.json", "identity.pem"):
        (HOME / name).unlink(missing_ok=True)
    identity()


def clear_settings():
    """Back to a fresh installation. Received files and the transfer history stay."""
    reset_identity()
    call_user("disable", SERVICE, PRODUCT_GUI_SERVICE, check=True)
    for name in ("permissions.json", "active-settings.json", "found-address.json", "ui.json", "language", "audio-volume",
                 "return-state", "file-sharing-shortcut", "file-sharing/settings.json"):
        (HOME / name).unlink(missing_ok=True)


def local_fingerprint(cert):
    public_cert = subprocess.check_output(["openssl", "x509", "-in", cert, "-outform", "DER"])
    return hashlib.sha256(public_cert).hexdigest()


class DesktopNotReady(ValueError):
    pass


def desktop_ready(env):
    return display_endpoints(env)["wayland"] == "socket-present" and bool(env.get("HYPRLAND_INSTANCE_SIGNATURE"))


def issue(env):
    if os.geteuid() == 0:
        return ValueError("Run DeskSkim from your regular graphical login.")
    if not desktop_ready(env):
        return DesktopNotReady("Wayland display unavailable. Sign in to the Omarchy desktop.")
    if uinput_access() != "write-access-reported":
        return ValueError("Input unavailable. Restore this login's write access to /dev/uinput, then retry.")
    if not shutil.which("bwrap"):
        return ValueError("Restricted input unavailable. Install bubblewrap, then retry.")
    return None


def write_waynergy_config(cfg, peer, cert):
    write_private(cfg / "tls/cert", cert.read_bytes())
    write_private(cfg / "tls/hash" / peer["host"], f"SHA256:{peer['fingerprint']}\n".encode())
    write_private(cfg / "xkb_key_offset", b"8\n")
    # Deskflow forwards extended Windows scan codes for the two Win keys.
    # Waynergy adds the XKB offset here and removes it at the evdev boundary.
    write_private(cfg / "config.ini", b"[raw-keymap]\n0x15b = 125\n0x15c = 126\n")


def run(adapter):
    problem = issue(os.environ)
    if problem:
        raise problem
    configured = load_settings()
    peer = dict(configured, host=found_address(configured) or configured["host"]) if configured else {}
    if not peer:
        raise ValueError("Open DeskSkim from the application menu and verify the primary device.")
    if not adapter.is_absolute() or not os.access(adapter, os.X_OK):
        raise ValueError("Omarchy input adapter unavailable. Select the tested Waynergy executable during setup.")
    cert = HOME / "identity.pem"
    if not cert.is_file():
        raise ValueError("Local identity unavailable. Reinstall the DeskSkim login entry and confirm pairing again.")
    graphical_runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    display = graphical_runtime / os.environ.get("WAYLAND_DISPLAY", "wayland-0")
    with tempfile.TemporaryDirectory(prefix="deskskim-", dir=graphical_runtime) as scratch:
        work = Path(scratch)
        cfg = work / "config" / "waynergy"
        runtime = work / "runtime"
        runtime.mkdir(mode=0o700)
        write_waynergy_config(cfg, peer, cert)
        env = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_RUNTIME_DIR=str(runtime),
                   WAYLAND_DISPLAY=str(display), DESKSKIM_DESKTOP_RUNTIME_DIR=str(graphical_runtime))
        env.pop("WAYLAND_SOCKET", None)
        loopback = None
        if PRODUCT:
            # Fixed paths, so the settings window can show the level and change the volume while receiving.
            env["DESKSKIM_AUDIO_ACTIVITY"] = str(audio_activity_path())
            env["DESKSKIM_AUDIO_VOLUME"] = str(audio_volume_path())
            options = load_options()
            write_private(HOME / "active-settings.json", json.dumps(core_settings(options, peer)).encode())
            receive_environment(options, env)
            # Without a terminal Qt writes to the journal, and run_product_adapter() would not see what the programs report.
            env["QT_FORCE_STDERR_LOGGING"] = "1"
            # The runtime directory above is a private one. The sound of this computer is captured without the microphone too.
            env.setdefault("PIPEWIRE_RUNTIME_DIR", str(graphical_runtime))
            loopback = prepare_audio(options, env, graphical_runtime)
        listener = stop_peer = desktop_thread = None
        if PRODUCT:
            import socket
            listener = socket.socket(socket.AF_UNIX)
            env["DESKSKIM_PEER_BRIDGE"] = str(work / "desktop-bridge.sock")
            listener.bind(env["DESKSKIM_PEER_BRIDGE"])
            listener.listen(1)
            stop_peer = threading.Event()
            desktop_env = dict(os.environ)
            receive_environment(options, desktop_env)
            desktop_thread = threading.Thread(target=serve_desktop_peer, daemon=True,
                args=(listener, adapter.with_name("deskskim-clipboard"), desktop_env, peer, stop_peer))
            desktop_thread.start()
        command = [
            "bwrap", "--ro-bind", "/", "/", "--dev", "/dev", "--dev-bind", "/dev/uinput", "/dev/uinput",
            "--tmpfs", "/tmp", "--proc", "/proc", "--unshare-pid", "--die-with-parent",
            "--bind", str(work), str(work), str(adapter), "-e", "-b", "uinput",
            "-c", peer["host"], "-p", str(peer["port"]), "-N", peer["name"], "-L", "info",
        ]
        try:
            code = run_product_adapter(command, env, peer, configured) if PRODUCT else subprocess.call(command, env=env)
        finally:
            if listener:
                stop_peer.set()
                listener.close()
                desktop_thread.join(timeout=3)
            stop_audio(loopback)
        raise SystemExit(code)


def companion(name):
    """A program of the package. The window runs from its own copy, which remembers where the programs are."""
    here = Path(__file__).resolve().parent
    try:
        folder = Path(os.fsdecode((here / PROGRAMS).read_bytes()))
    except OSError:
        folder = here / "bin"  # started from the unpacked package
    return folder / name


def install(adapter):
    if not sys.platform.startswith("linux") or os.geteuid() == 0:
        raise ValueError("Install DeskSkim from a regular Omarchy user account.")
    adapter = adapter.resolve(strict=True)
    if not adapter.is_file() or not os.access(adapter, os.X_OK):
        raise ValueError("The input adapter must be an executable file.")
    companions = ["deskskim-omarchy-extension", "deskskim-clipboard"] if PREVIEW or PRODUCT else []
    if PRODUCT:
        companions.extend(("deskskim-audio-receiver", "deskskim-audio-sender", "deskskim-phone"))
    if any(not os.access(adapter.with_name(name), os.X_OK) for name in companions):
        raise ValueError("Keep the input adapter and its companion executables in the same directory.")
    installed = DATA / HOME.name
    kit = ["desk_client.py", "check_session.py", "product_discovery.py"]
    if PRODUCT:
        kit.extend(("product_view.py", "product_theme.py", "product_desktop.py", "product_phone.py",
                    "product-languages.json", "app-icon.png"))
    for module in kit:
        write_private(installed / module, Path(__file__).with_name(module).read_bytes())
    if PRODUCT:
        write_private(installed / PROGRAMS, os.fsencode(adapter.parent))
    identity()
    program = installed / "desk_client.py"
    quote = json.dumps
    profile = " --product" if PRODUCT else " --preview" if PREVIEW else ""
    title = "DeskSkim P3 Preview" if PREVIEW else "DeskSkim"
    icon = APP_ID if PRODUCT else "input-keyboard"
    service = f"""[Unit]
Description={title} Omarchy input client
After=graphical-session-pre.target
PartOf=graphical-session.target

[Service]
ExecStart=/usr/bin/python3 {quote(str(program))}{profile} run {quote(str(adapter))}
Restart=on-failure
RestartSec=4
RestartPreventExitStatus=78

[Install]
WantedBy=graphical-session.target
"""
    settings_command = f"/usr/bin/python3 {quote(str(program))}{profile} settings"
    desktop = f"""[Desktop Entry]
Type=Application
Name={title}
Comment=Pair and manage shared keyboard and mouse
Exec={settings_command}
Icon={icon}
Terminal=false
Categories=Utility;
"""
    write_private(CONFIG / "systemd/user" / SERVICE, service.encode())
    write_private(DATA / "applications" / f"{APP_ID}.desktop", desktop.encode())
    if PRODUCT:
        gui_service = f"""[Unit]
Description=DeskSkim application
After=graphical-session-pre.target
PartOf=graphical-session.target

[Service]
ExecStart={settings_command}

[Install]
WantedBy=graphical-session.target
"""
        write_private(CONFIG / "systemd/user" / PRODUCT_GUI_SERVICE, gui_service.encode())
        write_private(DATA / "icons/hicolor/512x512/apps" / f"{APP_ID}.png", (installed / "app-icon.png").read_bytes())
    call_user("daemon-reload", check=True)
    if not PRODUCT:
        call_user("enable", SERVICE, check=True)
    print("Open DeskSkim from the application menu to verify the primary device.")


def rollback():
    if not PRODUCT:
        raise ValueError("Rollback is available only for the DeskSkim product profile.")
    units = [CONFIG / "systemd/user" / name for name in (SERVICE, PRODUCT_GUI_SERVICE)]
    installed = [unit for unit in units if unit.exists()]
    if installed:
        call_user("disable", "--now", *(unit.name for unit in installed), check=True)
        for unit in installed:
            unit.unlink()
        call_user("daemon-reload", check=True)
    (DATA / "applications" / f"{APP_ID}.desktop").unlink(missing_ok=True)
    (DATA / "icons/hicolor/512x512/apps" / f"{APP_ID}.png").unlink(missing_ok=True)
    print("DeskSkim 已停用并移除菜单入口，配置可供下次安装使用。")


def show_settings():
    if PRODUCT:
        from product_view import show

        return show(sys.modules[__name__])
    import gi

    gi.require_version("Gtk", "4.0")
    from gi.repository import Gtk

    app = Gtk.Application(application_id=APP_ID)
    local = local_fingerprint(identity())

    def activate(application):
        title = "DeskSkim P3 Preview" if PREVIEW else "DeskSkim"
        window = Gtk.ApplicationWindow(application=application, title=title)
        window.set_default_size(540, 480)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        for side in ("top", "bottom", "start", "end"):
            getattr(box, "set_margin_" + side)(20)
        window.set_child(box)
        existing = load_settings()
        entries = []
        for key, label, default in (
            ("host", "_Primary device address", ""),
            ("port", "P_ort", "24881"),
            ("name", "This screen _name", os.uname().nodename),
            ("fingerprint", "Primary device SHA-256 _fingerprint", ""),
        ):
            title = Gtk.Label(label=label, xalign=0, use_underline=True)
            field = Gtk.Entry(text=str(existing.get(key, default)))
            title.set_mnemonic_widget(field)
            box.append(title)
            box.append(field)
            entries.append(field)
        fingerprint_label = Gtk.Label(label="This device SHA-256 fingerprint\n" + local, xalign=0, selectable=True)
        fingerprint_label.set_wrap(True)
        box.append(fingerprint_label)
        code = Gtk.Label(xalign=0, selectable=True)
        box.append(code)
        status = Gtk.Label(xalign=0, wrap=True, selectable=True)
        box.append(status)
        confirmed = Gtk.CheckButton(label="I verified the fingerprint on the primary device")
        box.append(confirmed)
        buttons = Gtk.Box(spacing=8)
        box.append(buttons)
        connect = Gtk.Button(label="Save and connect")
        connect.set_sensitive(False)
        confirmed.connect("toggled", lambda control: connect.set_sensitive(control.get_active()))
        revoke = Gtk.Button(label="Revoke trust")
        buttons.append(connect)
        buttons.append(revoke)
        revoke.set_sensitive(bool(existing))

        def refresh():
            try:
                peer = settings(*(entry.get_text() for entry in entries))
                code.set_label("Pairing code  " + pairing_code(peer["fingerprint"], local))
            except ValueError:
                code.set_label("")
        def changed(_entry):
            confirmed.set_active(False)
            refresh()

        def save(_button):
            try:
                peer = settings(*(entry.get_text() for entry in entries))
                write_private(HOME / "peer.json", json.dumps(peer).encode())
                revoke.set_sensitive(True)
                problem = issue(os.environ)
                if problem:
                    status.set_label(str(problem))
                    return
                call_user("restart", SERVICE, check=True)
                status.set_label("Connecting. On the primary device, compare the pairing code and approve this device.")
            except (ValueError, OSError, subprocess.SubprocessError) as error:
                status.set_label(str(error))

        def forget(_button):
            try:
                call_user("stop", SERVICE, check=True)
                (HOME / "peer.json").unlink(missing_ok=True)
                entries[-1].set_text("")
                revoke.set_sensitive(False)
                status.set_label("Trust revoked. Verify the primary device to connect again.")
            except (OSError, subprocess.SubprocessError) as error:
                status.set_label(str(error))

        for entry in entries:
            entry.connect("changed", changed)
        connect.connect("clicked", save)
        revoke.connect("clicked", forget)
        refresh()
        status.set_label(str(issue(os.environ) or (
            "Verify the primary device's fingerprint before connecting." if not existing
            else call_user("is-active", SERVICE, capture_output=True, text=True).stdout.strip().capitalize()
        )))
        window.present()

    app.connect("activate", activate)
    return app.run([])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--preview", action="store_true", help="Use the independent P3 identity and login entry")
    profiles.add_argument("--product", "--product-preview", action="store_true", help="Use the DeskSkim profile")
    commands = parser.add_subparsers(required=True, dest="command")
    commands.add_parser("install").add_argument("adapter", type=Path)
    commands.add_parser("run").add_argument("adapter", type=Path)
    commands.add_parser("settings")
    commands.add_parser("rollback")
    args = parser.parse_args()
    if args.preview:
        select_preview_profile()
    if args.product:
        select_product_profile()
    try:
        if args.command == "install":
            install(args.adapter)
        elif args.command == "run":
            run(args.adapter)
        elif args.command == "rollback":
            rollback()
        else:
            return show_settings()
    except DesktopNotReady as error:
        print(error, file=sys.stderr)
        return os.EX_TEMPFAIL
    except (ValueError, KeyError, OSError, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        return 78
    return 0


if __name__ == "__main__":
    sys.exit(main())
