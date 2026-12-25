"""Find DeskSkim controllers on the local network.

The packets are described in src/discovery/protocol.h, the C++ version of this file. Nothing in an answer is encrypted or
proves anything: it may only fill in an address. The certificate is checked when connecting.

For a window:

    finder = Finder(on_found, on_changed, on_finished, deliver=GLib.idle_add)
    finder.start()   when the page opens and for "search again"; forgets what was found before
    finder.stop()    when the page closes; no callback follows

on_found(controller) and on_changed(controller) get a Controller, on_finished() gets nothing. finder.controllers has all of
them in the order they answered. A search ends after about five seconds. Show the name and the system as plain text.
"""
import hashlib
import ipaddress
import json
import os
import re
import secrets
import select
import socket
import subprocess
import threading
import time
import unicodedata
from collections import deque
from dataclasses import dataclass, field, replace

PORT = 24881
SIZE = 160
HEADER = b"DeskSkim\x01"
QUERY, ANSWER = b"\x01", b"\x02"
ROUNDS = 5
STEP_SECONDS, STEP_SIZE, MOST_WALKED = 0.05, 16, 1024
MOST_CONTROLLERS, MOST_ADDRESSES = 64, 8
TUNNEL = re.compile(
    r"^(utun|tun|tap|ppp|ipsec|wg|zt|tailscale|docker|br-|veth|virbr|vmnet|vboxnet|lxc|lxd|podman|cni|flannel|awdl|llw|anpi)"
    r"|tap-windows|wintun|wireguard|openvpn|zerotier|tailscale|hamachi|radmin|\bvpn\b", re.IGNORECASE)


@dataclass(frozen=True)
class Controller:
    name: str
    system: str  # "Windows", "macOS", "Ubuntu"…, can be empty
    identity: str  # identity_of() its certificate
    port: int  # TCP, usually 24881
    addresses: list = field(default_factory=list)  # IPv4, never empty; connect to the first one


@dataclass(frozen=True)
class Network:
    """An IPv4 network this computer has an address in."""
    address: str
    prefix: int
    broadcast: str

    @property
    def range(self):
        return ipaddress.ip_network(f"{self.address}/{self.prefix}", strict=False)

    def contains(self, address):
        return ipaddress.ip_address(address) in self.range


def identity_of(fingerprint):
    """The identity a controller answers with, from the SHA-256 fingerprint of its certificate in hexadecimal digits."""
    return hashlib.sha256(b"DeskSkim desktop peer identity v1:" + bytes.fromhex(fingerprint)).hexdigest()


def discovery_port():
    text = os.environ.get("DESKSKIM_DISCOVERY_PORT", "")
    return int(text) if text.isascii() and text.isdigit() and 0 < int(text) < 65536 else PORT


def plain_text(text):
    """Text from the network, without line breaks, control or direction characters."""
    return "".join(c for c in text if unicodedata.category(c) not in ("Cc", "Cf", "Cs", "Co", "Zl", "Zp")).strip()


def query_packet(token):
    return (HEADER + QUERY + bytes(2) + token).ljust(SIZE, b"\0")


def parse_answer(packet, token):
    """The Controller in an answer to the query with this token, without an address. None for anything else."""
    if len(packet) != SIZE or not packet.startswith(HEADER + ANSWER) or packet[12:20] != token:
        return None
    texts = []
    for part in (packet[52:72], packet[72:]):
        text, _, rest = part.partition(b"\0")
        if rest.strip(b"\0"):
            return None
        try:
            texts.append(plain_text(text.decode()))
        except UnicodeDecodeError:
            return None
    system, name = texts
    port = int.from_bytes(packet[10:12], "big")
    return Controller(name, system, packet[20:52].hex(), port) if name and port else None


def parse_networks(adapters):
    """Networks behind a cable or Wi-Fi in the output of `ip -json -4 address`."""
    found = []
    for adapter in adapters:
        flags = adapter.get("flags", [])
        if ("LOWER_UP" not in flags or "LOOPBACK" in flags or "POINTOPOINT" in flags or
                TUNNEL.search(adapter.get("ifname", ""))):
            continue
        for entry in adapter.get("addr_info", []):
            address, prefix = entry.get("local"), entry.get("prefixlen", 0)
            if entry.get("family") == "inet" and address and 1 <= prefix <= 30:
                network = ipaddress.ip_network(f"{address}/{prefix}", strict=False)
                found.append(Network(address, prefix, str(network.broadcast_address)))
    return found


def attached_networks():
    try:
        output = subprocess.run(["ip", "-json", "-4", "address"], capture_output=True, timeout=5, check=True).stdout
        return parse_networks(json.loads(output))
    except (OSError, ValueError, subprocess.SubprocessError):
        return []


def neighbours(network, last=""):
    """Every address to ask one by one, for a firewall that drops the answers to a broadcast.

    A network larger than 256 addresses is not walked, except for the 256 around the last known address.
    """
    walked = network.range
    if network.prefix < 24:
        try:
            if not network.contains(last):
                return []
        except ValueError:
            return []
        walked = ipaddress.ip_network(f"{last}/24", strict=False)
        # Inside a larger network, .0 and .255 are ordinary addresses.
        return [str(address) for address in walked if str(address) != network.address]
    return [str(address) for address in walked.hosts() if str(address) != network.address]


class Search:
    """One search on the calling thread."""

    def __init__(self, on_found, on_changed=None, stopped=None, networks=attached_networks, port=None, interval=1.0):
        self.controllers = []
        self.on_found, self.on_changed = on_found, on_changed
        self.stopped = stopped or threading.Event()
        self.networks, self.port, self.interval = networks, port or discovery_port(), interval
        self.token = secrets.token_bytes(8)
        self.answered = set()

    def run(self, last_address="", identity=""):
        """Returns when the search is over or stopped. With an identity, answers from others do not save asking every address."""
        channels = []
        try:
            for network in self.networks():
                channel = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                channels.append((network, channel))
                channel.setblocking(False)
                channel.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
                try:
                    channel.bind((network.address, 0))
                except OSError:  # the address is gone
                    channels.pop()
                    channel.close()
            self._ask(channels, last_address, identity)
        finally:
            for _, channel in channels:
                channel.close()

    def _ask(self, channels, last_address, identity):
        query, walk = query_packet(self.token), deque()
        start = time.monotonic()
        for turn in range(ROUNDS):
            seen = set()
            for network, channel in channels:
                self._send(channel, query, network.broadcast)
                # The second round gives a broadcast time to be answered first. The fourth repeats it for lost packets.
                if turn % 2 == 0 or network.range in seen or (not identity and network in self.answered):
                    continue
                seen.add(network.range)
                walk.extend((channel, address) for address in neighbours(network, last_address)[:MOST_WALKED - len(walk)])
            end = start + (turn + 1) * self.interval
            while (left := end - time.monotonic()) > 0:
                if self.stopped.is_set():
                    return
                for _ in range(min(STEP_SIZE, len(walk))):
                    channel, address = walk.popleft()
                    self._send(channel, query, address)
                self._read(channels, min(left, STEP_SECONDS))
                if self.stopped.is_set():
                    return

    def _send(self, channel, query, address):
        try:
            channel.sendto(query, (address, self.port))
        except OSError:  # no route, or a full buffer; the next round asks again
            pass

    def _read(self, channels, seconds):
        by_socket = {channel: network for network, channel in channels}
        deadline = time.monotonic() + seconds
        while not self.stopped.is_set() and (left := deadline - time.monotonic()) > 0:
            if not by_socket:
                self.stopped.wait(left)
                return
            for channel in select.select(list(by_socket), [], [], left)[0]:
                try:
                    data, (sender, port) = channel.recvfrom(SIZE + 1)
                except OSError:
                    continue
                self.take(by_socket[channel], data, sender, port, [network for network, _ in channels])
                if self.stopped.is_set():
                    return

    def take(self, network, data, sender, port, networks=()):
        answer = parse_answer(data, self.token)
        if not answer or port != self.port or not network.contains(sender):
            return
        # Two adapters in one network: an answer to either is an answer from that network.
        self.answered.update(other for other in networks if other.contains(sender))
        for index, known in enumerate(self.controllers):
            if known.identity != answer.identity:
                continue
            # Whoever answers first is believed. A later answer in its name adds an address, nothing else.
            if sender not in known.addresses and len(known.addresses) < MOST_ADDRESSES:
                self.controllers[index] = replace(known, addresses=[*known.addresses, sender])
                if self.on_changed:
                    self.on_changed(self.controllers[index])
            return
        if len(self.controllers) < MOST_CONTROLLERS:
            self.controllers.append(replace(answer, addresses=[sender]))
            self.on_found(self.controllers[-1])


class Finder:
    """Searches in the background. Create, start and stop it on the thread that `deliver` calls back on."""

    def __init__(self, on_found, on_changed=None, on_finished=None, deliver=None, **setup):
        self.controllers = []
        self._callbacks = {"found": on_found, "changed": on_changed, "finished": on_finished}
        self._deliver = deliver or (lambda call, *args: call(*args))
        self._setup = setup
        self._stopped = None

    @property
    def searching(self):
        return self._stopped is not None

    def start(self, last_address="", identity=""):
        self.stop()
        self.controllers = []
        stopped = self._stopped = threading.Event()

        def report(kind, controller=None):
            self._deliver(self._handle, stopped, kind, controller)

        def work():
            Search(lambda controller: report("found", controller), lambda controller: report("changed", controller),
                   stopped, **self._setup).run(last_address, identity)
            report("finished")

        threading.Thread(target=work, name="discovery", daemon=True).start()

    def stop(self):
        if self._stopped:
            self._stopped.set()
        self._stopped = None

    def _handle(self, stopped, kind, controller):
        # A search that was stopped or replaced can still have something on the way.
        if stopped is self._stopped:
            if kind == "found":
                self.controllers.append(controller)
            elif kind == "changed":
                self.controllers = [controller if known.identity == controller.identity else known
                                    for known in self.controllers]
            else:
                self._stopped = None
            if call := self._callbacks[kind]:
                call(controller) if controller else call()
        return False  # GLib.idle_add: do not call again


def find_address(identity, port, last_address="", tried=(), stopped=None, **setup):
    """Look for the controller with this identity. Returns an address that is not in `tried`, or None."""
    found = []
    stop = threading.Event()

    def consider(controller):
        if controller.identity == identity and controller.port == port:
            if fresh := [address for address in controller.addresses if address not in tried]:
                found.append(fresh[0])
                stop.set()

    class Either:
        @staticmethod
        def is_set():
            return stop.is_set() or bool(stopped and stopped.is_set())

        @staticmethod
        def wait(seconds):
            return (stopped or stop).wait(seconds)

    Search(consider, consider, Either, **setup).run(last_address, identity)
    return found[0] if found else None
