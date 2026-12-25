"""Check the search for controllers against the packets that the C++ version is tested with, and on this computer alone."""

import json
import socket
import threading
import time
import unittest
from pathlib import Path

import product_discovery
from product_discovery import Controller, Finder, Network, Search, find_address, neighbours, parse_answer, parse_networks

HERE = Path(__file__).resolve().parent
# In the repository, or next to this file when the tests run from an unpacked package.
SAMPLES = next(path for path in (HERE / "samples.json", *(folder / "src/discovery/samples.json" for folder in HERE.parents))
               if path.is_file())
LOCAL = Network("127.0.0.1", 8, "127.0.0.1")
IDENTITY, OTHER = "a" * 64, "b" * 64


def answer(token, identity=IDENTITY, name="Studio", port=24881, system="macOS"):
    return (b"DeskSkim\x01\x02" + port.to_bytes(2, "big") + token + bytes.fromhex(identity) +
            system.encode().ljust(20, b"\0") + name.encode().ljust(88, b"\0"))


class Responder:
    """A controller at one address. Counts the questions."""

    def __init__(self, port=0, address="127.0.0.1", **profile):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind((address, port))
        self.port, self.profile, self.asked = self.socket.getsockname()[1], profile, 0
        threading.Thread(target=self.work, daemon=True).start()

    def work(self):
        while True:
            try:
                query, sender = self.socket.recvfrom(2000)
            except OSError:
                return
            if not query:
                return
            self.asked += 1
            self.socket.sendto(answer(query[12:20], **self.profile), sender)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as wake:
            wake.sendto(b"", self.socket.getsockname())
        time.sleep(0.02)
        self.socket.close()


class DiscoveryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.samples = json.loads(SAMPLES.read_text(encoding="utf-8"))

    def test_reads_and_writes_the_samples(self):
        self.assertGreater(len(self.samples["answers"]), 3)
        for sample in self.samples["queries"]:
            token, packet = bytes.fromhex(sample["token"]), bytes.fromhex(sample["packet"])
            self.assertEqual(product_discovery.query_packet(token), packet)
            self.assertIsNone(parse_answer(packet, token))
        for sample in self.samples["answers"] + self.samples["received"]:
            packet = bytes.fromhex(sample["packet"])
            self.assertEqual(parse_answer(packet, bytes.fromhex(sample["token"])),
                             Controller(sample["name"], sample["system"], sample["identity"], sample["port"]))
            self.assertIsNone(parse_answer(packet, b"another "))
        token = bytes.fromhex(self.samples["answers"][0]["token"])
        for sample in self.samples["notAnswers"]:
            self.assertIsNone(parse_answer(bytes.fromhex(sample["packet"]), token), sample["why"])
        for sample in self.samples["identities"]:
            self.assertEqual(product_discovery.identity_of(sample["fingerprint"]), sample["identity"])

    def test_cleans_text_from_the_network(self):
        self.assertEqual(product_discovery.plain_text(" Mac\n\u202eBook\u200b\x1b "), "MacBook")

    def test_leaves_out_tunnels_and_loopback(self):
        def adapter(name, address, prefix=24, flags=("BROADCAST", "UP", "LOWER_UP")):
            return {"ifname": name, "flags": list(flags),
                    "addr_info": [{"family": "inet", "local": address, "prefixlen": prefix}]}
        found = parse_networks([
            adapter("lo", "127.0.0.1", 8, ("LOOPBACK", "UP", "LOWER_UP")), adapter("wg0", "10.9.0.2"),
            adapter("ppp0", "10.8.0.2", 24, ("POINTOPOINT", "UP", "LOWER_UP")), adapter("docker0", "172.17.0.1", 16),
            adapter("enp3s0", "192.168.7.10"), adapter("wlan0", "10.1.0.5", 16), adapter("eth1", "192.168.9.1", 24, ("UP",)),
            adapter("eth2", "192.0.2.1", 32), {"ifname": "eth3", "flags": ["UP", "LOWER_UP"]}])
        self.assertEqual(found, [Network("192.168.7.10", 24, "192.168.7.255"), Network("10.1.0.5", 16, "10.1.255.255")])

    def test_walks_only_small_networks(self):
        home = neighbours(Network("192.168.7.10", 24, "192.168.7.255"))
        self.assertEqual((len(home), home[0], home[-1]), (253, "192.168.7.1", "192.168.7.254"))
        self.assertNotIn("192.168.7.10", home)
        office = Network("10.1.0.5", 16, "10.1.255.255")
        self.assertEqual(neighbours(office), [])
        self.assertEqual(neighbours(office, "10.2.0.1"), [])
        self.assertEqual(neighbours(office, "studio.local"), [])
        around = neighbours(office, "10.1.44.9")
        self.assertEqual((len(around), around[0]), (256, "10.1.44.0"))

    def test_counts_a_controller_once(self):
        found, changed = [], []
        search = Search(found.append, changed.append, port=24881)
        wired, wireless = Network("192.168.7.10", 24, "192.168.7.255"), Network("10.1.0.5", 16, "10.1.255.255")
        good = answer(search.token)
        search.take(wired, good, "192.168.7.2", 24881)
        search.take(wired, good, "192.168.7.2", 24881)
        search.take(wireless, answer(search.token, name="Someone else"), "10.1.3.4", 24881)
        search.take(wired, answer(search.token, OTHER), "192.168.7.3", 24881)
        self.assertEqual((len(found), len(changed), len(search.controllers)), (2, 1, 2))
        self.assertEqual(search.controllers[0].addresses, ["192.168.7.2", "10.1.3.4"])
        self.assertEqual(search.controllers[0].name, "Studio")

    def test_believes_only_answers_to_its_question(self):
        search = Search(lambda _: None, port=24881)
        network, good = Network("192.168.7.10", 24, "192.168.7.255"), answer(search.token)
        for data, sender, port in ((answer(b"another "), "192.168.7.2", 24881), (good, "192.168.7.2", 24882),
                                   (good, "192.168.8.2", 24881), (good + b"\0", "192.168.7.2", 24881),
                                   (good[:-1], "192.168.7.2", 24881), (b"x" * 161, "192.168.7.2", 24881)):
            search.take(network, data, sender, port)
        self.assertEqual(search.controllers, [])
        for number in range(200):
            search.take(network, answer(search.token, f"{number:064x}"), "192.168.7.2", 24881)
        self.assertEqual(len(search.controllers), 64)

    def test_finds_a_controller_in_the_background(self):
        events, over = [], threading.Event()

        def finished():
            events.append("finished")
            over.set()

        with Responder() as responder:
            finder = Finder(events.append, on_finished=finished, networks=lambda: [LOCAL], port=responder.port, interval=0.05)
            finder.start()
            self.assertTrue(finder.searching)
            self.assertTrue(over.wait(5))
            self.assertEqual(events, [Controller("Studio", "macOS", IDENTITY, 24881, ["127.0.0.1"]), "finished"])
            self.assertFalse(finder.searching)
            self.assertEqual(finder.controllers, events[:1])
            # A search begins empty, and nothing follows a stop.
            waiting = []
            finder = Finder(events.append, on_finished=finished, deliver=lambda *call: waiting.append(call),
                            networks=lambda: [LOCAL], port=responder.port, interval=0.05)
            finder.start()
            time.sleep(0.5)
            finder.stop()
            self.assertGreater(len(waiting), 1)
            for call, *arguments in waiting:
                self.assertFalse(call(*arguments))
            self.assertEqual((len(events), finder.controllers), (2, []))

    def test_finishes_without_anyone(self):
        with Responder() as free:
            port = free.port
        for networks in ([LOCAL], []):
            search = Search(lambda _: None, networks=lambda: networks, port=port, interval=0.02)
            search.run()
            self.assertEqual(search.controllers, [])

    def test_asks_every_address(self):
        """A firewall that drops the answers to a broadcast lets the answer to a direct question through."""
        try:
            responder = Responder(address="127.0.0.6")
        except OSError:
            self.skipTest("this system has only one loopback address")
        with responder:
            search = Search(lambda _: None, networks=lambda: [Network("127.0.0.1", 28, "127.0.0.15")],
                            port=responder.port, interval=0.2)
            search.run()
            self.assertEqual([controller.addresses for controller in search.controllers], [["127.0.0.6"]])

    def test_looks_for_one_identity(self):
        def look(tried=(), port=24881):
            return find_address(IDENTITY, port, tried=tried, networks=lambda: [LOCAL], interval=0.02)

        product_discovery_port = product_discovery.discovery_port
        self.addCleanup(setattr, product_discovery, "discovery_port", product_discovery_port)
        with Responder() as responder:
            product_discovery.discovery_port = lambda: responder.port
            self.assertEqual(look(), "127.0.0.1")
            self.assertIsNone(look(tried={"127.0.0.1"}))
            self.assertIsNone(look(port=24999))
        with Responder(identity=OTHER) as stranger:
            product_discovery.discovery_port = lambda: stranger.port
            self.assertIsNone(look())
            self.assertGreater(stranger.asked, 1)
            stopped = threading.Event()
            stopped.set()
            start = time.monotonic()
            self.assertIsNone(find_address(IDENTITY, 24881, stopped=stopped, networks=lambda: [LOCAL]))
            self.assertLess(time.monotonic() - start, 0.5)


if __name__ == "__main__":
    unittest.main()
