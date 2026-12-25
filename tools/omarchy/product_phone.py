"""Exchanges files with one phone through the `deskskim-phone` process.

src/phone/phone_protocol.h describes the messages. States, order and wording follow src/fork/product-ui/PhoneSession.cpp.
"""

from dataclasses import dataclass, replace
import json
import os
from pathlib import Path
import re
import subprocess
import time

from gi.repository import GLib


# The limits in phone_protocol.h.
MAX_LINE = 64 * 1024
MAX_FILES = 100
FILE_LIMIT = 1024 ** 3
IDLE_MINUTES = 10

KEPT_RESULTS = 50
EXIT_SECONDS = 3
FIREWALL_SETTINGS = Path("/etc/ufw/ufw.conf")

# No process, no QR code yet, ready to be scanned, a phone is connected, over and not started again.
IDLE, STARTING, WAITING, LINKED, ENDED = "idle", "starting", "waiting", "linked", "ended"

RUNNING = "running"
READY = "ready"              # the phone can download it
INTERRUPTED = "interrupted"  # the download broke off, the phone can start again
CANCELLED = "cancelled"      # stopped on the phone, which can start it again
CHANGED = "changed"          # not the file that was added, so it has to be added again
FINISHED = "finished"
FAILED = "failed"            # only for a file from the phone


def readable(path):
    """The path with a mark in place of bytes that are not text."""
    return os.fsencode(path).decode(errors="replace")


@dataclass
class Item:
    """One row. An offered file has one, or one for each download while the phone fetches it several times at once."""

    key: str
    name: str
    incoming: bool = False
    file: str = ""  # the number of an offered file
    transfer: str = ""
    path: str = ""
    bytes: int = 0
    total: int = 0
    stage: str = READY


@dataclass(frozen=True)
class Code:
    address: str = ""  # as typed on the phone
    port: int = 0
    encrypted: bool = False
    rows: tuple = ()  # "1" is dark


@dataclass(frozen=True)
class Ending:
    """What happened, short enough for the card, and what to do now."""

    title: str
    advice: str
    problem: bool = False


class Service:
    """One run of the program. Nothing here waits for it, except stop() when the application leaves."""

    def __init__(self, command, directory, received, gone):
        self.received, self.gone = received, gone
        self.incoming, self.outgoing = b"", b""
        self.reader = self.writer = 0
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0,
                                        env=dict(os.environ, DESKSKIM_PEER_DIR=str(directory)))
        for pipe in (self.process.stdin, self.process.stdout):
            os.set_blocking(pipe.fileno(), False)
        self.reader = GLib.io_add_watch(self.process.stdout.fileno(), GLib.PRIORITY_DEFAULT,
                                        GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, self.read)

    def send(self, message):
        if self.process.stdin.closed:
            return
        self.outgoing += json.dumps(message, ensure_ascii=False).encode() + b"\n"
        if not self.writer:
            self.write()

    def write(self, *_event):
        try:
            while self.outgoing:
                self.outgoing = self.outgoing[os.write(self.process.stdin.fileno(), self.outgoing):]
        except BlockingIOError:
            if not self.writer:
                self.writer = GLib.io_add_watch(self.process.stdin.fileno(), GLib.PRIORITY_DEFAULT,
                                                GLib.IO_OUT | GLib.IO_HUP | GLib.IO_ERR, self.write)
            return True
        except OSError:
            self.outgoing = b""  # it is gone, which the reader reports
        self.writer = 0
        return False

    def read(self, *_event):
        try:
            data = os.read(self.process.stdout.fileno(), MAX_LINE)
        except BlockingIOError:
            return True
        except OSError:
            data = b""
        *lines, self.incoming = (self.incoming + data).split(b"\n")
        for line in lines:
            try:
                event = json.loads(line)
            except ValueError:
                continue
            if self.received and isinstance(event, dict):
                self.received(event)
        if data:
            return True
        self.reader = 0
        if gone := self.gone:
            self.leave()
            gone()
        return False

    def leave(self):
        """Nobody listens any more. The program ends by itself; one that hangs is stopped."""
        self.received = self.gone = None
        deadline = time.monotonic() + EXIT_SECONDS

        def check():
            if self.process.poll() is None and time.monotonic() < deadline:
                return True
            self.stop(0)
            return False

        GLib.timeout_add(50, check)

    def stop(self, patience=0.3):
        """The program ends when its input closes. Nothing may keep the port open after this."""
        self.received = self.gone = None
        for source in (self.reader, self.writer):
            if source:
                GLib.source_remove(source)
        self.reader = self.writer = 0
        for pipe in (self.process.stdin, self.process.stdout):
            pipe.close()
        try:
            self.process.wait(patience)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()


class PhoneSession:
    """Belongs to the application rather than to a window, so a phone stays connected while the pages are built again.

    The window that shows it is its owner and answers phone_options(), phone_changed() and phone_notice(text).
    """

    def __init__(self, command, directory, fill, size_label):
        self.command, self.directory = command, directory
        self.fill, self.size_label = fill, size_label
        self.owner = None
        self.service = None
        self.services = []  # with those that are still busy ending
        self.state = IDLE
        self.was_linked = False
        # What was meant for one phone must not reach the next one. This changes when the files that wait are given up,
        # not when a new code takes the place of one that nobody scanned.
        self.round = 0
        self.wanted = []  # offered to a phone that has not connected yet
        self.reason = ""
        self.forget()

    def forget(self):
        self.phone = ""
        self.left = False
        self.code = Code()
        self.networks = []  # (id, name, address)
        self.network = ""
        self.rows = []
        self.rejected = []  # reasons collected until every path has an answer
        self.unanswered = 0

    @property
    def linked(self):
        return self.state == LINKED

    @property
    def away(self):
        """The phone is connected but not on the page. It can come back without a new code."""
        return self.linked and self.left

    @property
    def active(self):
        return self.state not in (IDLE, ENDED)

    def changed(self):
        if self.owner:
            self.owner.phone_changed()

    def notice(self, text):
        if self.owner:
            self.owner.phone_notice(text)

    # What the window asks for

    def begin(self):
        """Every QR code needs a new process. Ends the previous one."""
        # A code that nobody scanned takes its files along to the next one.
        files = [] if self.was_linked else self.wanted
        self.release()
        self.round += self.was_linked
        self.was_linked = False
        self.forget()
        self.reason = ""
        self.wanted = list(files)
        self.state = STARTING
        try:
            self.service = Service(self.command, self.directory, self.handle, lambda: self.finish("stopped"))
        except OSError:
            self.finish("failedToStart")
            return
        self.services = [service for service in self.services if service.process.poll() is None] + [self.service]
        self.send(op="start", **self.owner.phone_options())
        self.add(files)
        self.changed()

    def close_window(self):
        """Without a phone this makes the QR code invalid. A connected phone stays connected."""
        self.wanted = []
        self.round += not self.linked
        if self.state == ENDED:
            self.state = IDLE
            self.changed()
            return
        service = self.service
        if not service:
            return
        self.send(op="window", open=False)

        def check():
            # Without a window and without a phone nothing may keep listening, not even a service that does not answer.
            if service is self.service and not self.linked:
                self.disconnect()
            return False

        GLib.timeout_add_seconds(EXIT_SECONDS, check)

    def disconnect(self):
        self.release()
        self.finish("disconnected")

    def quit(self):
        """The application leaves."""
        self.owner = self.service = None
        self.state = IDLE
        for service in self.services:
            service.stop()
        self.services = []

    def add(self, paths):
        if not self.active:
            return False
        batch, used = [], 0
        # Escapes can make a path longer than it looks.
        room = MAX_LINE // 4
        for path in paths:
            if readable(path) != path:
                # Messages are UTF-8, and a path that is not would spoil the whole line.
                self.reject(path, "")
                continue
            existing = next((item for item in self.rows if not item.incoming and item.path == path), None)
            if existing:
                if existing.stage == RUNNING:
                    continue
                # The file may have changed since, so the new offer takes the place of the old one.
                self.send(op="remove", id=existing.file)
                self.rows.remove(existing)
            size = len(os.fsencode(path)) + 3
            if batch and used + size > room:
                self.send(op="add", paths=batch)
                batch, used = [], 0
            batch.append(path)
            used += size
            self.unanswered += 1
            if not self.linked and path not in self.wanted:
                self.wanted.append(path)
        if batch:
            self.send(op="add", paths=batch)
        self.report_rejected()
        return True

    def cancel(self, key):
        item = self.find(key)
        if not item:
            return
        if item.incoming or self.shares_file(item):
            self.send(op="cancel", id=item.transfer)
            return
        # Taking the file off the list also stops its download.
        if item.path in self.wanted:
            self.wanted.remove(item.path)
        self.send(op="remove", id=item.file)
        self.rows.remove(item)
        self.changed()

    def add_again(self, key):
        item = self.find(key)
        if item and not item.incoming:
            self.add([item.path])
            self.changed()

    def select_network(self, network):
        self.send(op="network", id=network)

    # What the service reports

    def send(self, **message):
        if self.service:
            self.service.send(message)

    def release(self):
        """Lets go of a process that is still busy ending."""
        if self.service:
            self.send(op="disconnect")
            self.service.leave()
            self.service = None

    def finish(self, reason):
        # The process closes its port before it says so and leaves by itself.
        if self.service:
            self.service.leave()
            self.service = None
        phone = self.phone
        self.forget()
        self.phone = phone
        self.reason = reason
        wanted = reason in ("closed", "disconnected")
        self.state = IDLE if wanted else ENDED
        if wanted:
            self.wanted = []
            self.round += 1
        self.changed()

    def handle(self, event):
        op = event.get("op")
        if op == "networks":
            self.network = event.get("selected", "")
            self.networks = [(row["id"], row["name"], row["address"]) for row in event.get("networks", [])]
        elif op == "qr":
            if self.linked:
                return
            self.state = WAITING
            # Browsers add the scheme by themselves unless it is https.
            self.code = Code(event.get("url", "").removeprefix("http://"), event.get("port", 0),
                             event.get("encrypted") is True, tuple(event.get("rows", [])))
        elif op == "phone":
            self.state = LINKED
            self.was_linked = True
            self.wanted = []
            self.left = False
            self.phone = event.get("name", "")
        elif op == "presence":
            self.left = event.get("present") is False
        elif op == "added":
            file = event.get("file", {})
            number = file.get("id", "")
            self.rows.insert(0, Item(key=f"file-{number}", file=number, name=file.get("name", ""),
                                     path=file.get("path", ""), total=file.get("size", 0)))
            self.answered()
        elif op == "rejected":
            self.reject(event.get("path", ""), event.get("reason", ""))
            self.answered()
        elif op == "removed":
            self.rows = [item for item in self.rows if item.incoming or item.file != event.get("id")]
        elif op == "transfer":
            (self.handle_upload if event.get("direction") == "in" else self.handle_download)(event)
        elif op == "ended":
            self.finish(event.get("reason", ""))
            return
        else:
            return
        self.changed()

    def find(self, key):
        return next((item for item in self.rows if item.key == key), None)

    def shares_file(self, item):
        """Whether the phone fetches the same file more than once right now."""
        return sum(not row.incoming and row.file == item.file for row in self.rows) > 1

    def handle_upload(self, event):
        number, state = event.get("id", ""), event.get("state")
        item = next((row for row in self.rows if row.incoming and row.transfer == number), None)
        if not item:
            item = Item(key=number, incoming=True, transfer=number, name=event.get("name", ""))
            self.rows.insert(0, item)
        item.bytes, item.total = event.get("bytes", 0), event.get("total", 0)
        item.stage = RUNNING
        if state == "cancelled":
            self.rows.remove(item)
        elif state == "done":
            item.stage = FINISHED
            item.path = event.get("path", "")
            item.name = Path(item.path).name or item.name
        elif state == "failed":
            item.stage = FAILED
            self.notice(self.fill("「%1」没有保存，请检查接收文件夹和磁盘空间。" if event.get("error") == "disk" else
                                  "「%1」没有传完，请在手机上重新发送。", item.name))
        results = [row for row in self.rows if row.incoming and row.stage != RUNNING]
        for row in results[KEPT_RESULTS:]:
            self.rows.remove(row)

    def handle_download(self, event):
        number, state = event.get("id", ""), event.get("state")
        item = next((row for row in self.rows if not row.incoming and row.transfer == number), None)
        if state == "running":
            if not item:
                item = next((row for row in self.rows if not row.incoming and row.file == event.get("file")), None)
                if not item:
                    return
                if item.stage == RUNNING:
                    another = replace(item, key=number)
                    self.rows.insert(self.rows.index(item) + 1, another)
                    item = another
                item.transfer = number
                item.stage = RUNNING
            item.bytes = event.get("bytes", 0)
            return
        if not item:
            return
        changed = state == "failed" and event.get("error") == "source"
        if changed:
            self.notice(self.fill("「%1」改过了，手机下载不了。请重新添加。", item.name))
        # The last download decides what the file is waiting for.
        if self.shares_file(item):
            self.rows.remove(item)
            return
        item.transfer = ""
        item.bytes = event.get("bytes", 0)
        item.stage = {"done": FINISHED, "cancelled": CANCELLED}.get(state, CHANGED if changed else INTERRUPTED)

    def reject(self, path, reason):
        if path in self.wanted:
            self.wanted.remove(path)
        name = Path(readable(path)).name
        if reason == "missing":
            text = self.fill("找不到「%1」，或者没有权限读取。", name)
        elif reason == "notFile":
            text = self.fill("「%1」不是普通文件，不能发送。", name)
        elif reason == "tooLarge":
            try:
                size = os.stat(path).st_size
            except OSError:
                size = 0
            text = self.fill("「%1」有 %2，超过单个文件 %3 的上限。", name, self.size_label(size), self.size_label(FILE_LIMIT))
        elif reason == "tooMany":
            text = self.fill("一次最多给手机 %1 个文件，「%2」没有加进去。", MAX_FILES, name)
        else:
            text = self.fill("「%1」没有加进去。", name)
        self.rejected.append(text)

    def answered(self):
        self.unanswered = max(0, self.unanswered - 1)
        self.report_rejected()

    def report_rejected(self):
        """Many files can be turned down at once. That makes one message."""
        if self.unanswered or not self.rejected:
            return
        first, *others = self.rejected
        self.rejected = []
        self.notice(self.fill("%1另外还有 %2 个文件没有加进去。", first, len(others)) if others else first)

    # What the window shows

    def items(self):
        """Files that need the user come first, then the moving ones, the ones that wait and the finished ones."""
        rank = {CHANGED: 0, RUNNING: 1, FINISHED: 3, FAILED: 3}
        return sorted(self.rows, key=lambda item: rank.get(item.stage, 2))

    def running(self):
        return sum(item.stage == RUNNING for item in self.rows)

    def ending(self):
        again = self.fill("重新显示二维码，再扫一次就能接着传。")
        linked = self.was_linked
        if self.reason == "phone":
            return Ending(self.fill("%1 已断开", self.phone), again)
        if self.reason == "idle":
            return Ending(self.fill("%1 分钟没有传输，已自动断开" if linked else "%1 分钟没有手机连接，二维码已失效",
                                    IDLE_MINUTES), again)
        if self.reason == "locked":
            return Ending(self.fill("电脑锁屏了，手机已自动断开" if linked else "电脑锁屏了，二维码已失效"), again)
        if self.reason == "sleep":
            return Ending(self.fill("电脑睡眠了，手机已自动断开" if linked else "电脑睡眠了，二维码已失效"), again)
        title, advice = {
            "network": ("电脑的网络断了，手机已断开", "网络恢复后，重新显示二维码，再扫一次。"),
            "noNetwork": ("电脑没有连上局域网", "连上 Wi-Fi 或网线后，再显示二维码。"),
            "port": ("没能显示二维码，端口被占用", "关掉一些程序，或者重启电脑，然后再试一次。"),
            "encryption": ("没能打开加密，二维码没有显示",
                           "可以再试一次，或者在「设置 → 权限」里关掉「加密手机传输」。"),
            "failedToStart": ("没能启动手机传输", "再试一次。还是不行，就重新安装 DeskSkim。"),
        }.get(self.reason, ("手机传输意外停止了", "没有传完的文件需要重新传。重新显示二维码，再扫一次。"))
        return Ending(self.fill(title), self.fill(advice), True)

    def describe(self, item):
        way = self.fill("来自 %1" if item.incoming else "发到 %1", self.phone)
        total = self.size_label(item.total)
        if item.stage == RUNNING:
            return self.fill("%1，%2，共 %3", way, self.size_label(item.bytes), total)
        if item.stage == CHANGED:
            return self.fill("文件改过了，请重新添加")
        return self.fill({
            READY: "%1，%2，等手机下载",
            INTERRUPTED: "%1，%2，没有传完，等手机重新下载",
            CANCELLED: "%1，%2，已取消，手机可以重新下载",
            FINISHED: "%1，%2，已保存" if item.incoming else "%1，%2，已送达",
            FAILED: "%1，%2，没有传完",
        }[item.stage], way, total)

    def firewall_command(self):
        """Empty unless a firewall on this computer has to be told about the port."""
        if not self.code.port:
            return ""
        try:
            with FIREWALL_SETTINGS.open(encoding="utf-8", errors="replace") as stream:
                settings = stream.read(MAX_LINE)
        except OSError:
            return ""
        enabled = re.search(r'^\s*ENABLED\s*=\s*"?yes', settings, re.MULTILINE | re.IGNORECASE)
        return f"sudo ufw allow {self.code.port}/tcp" if enabled else ""
