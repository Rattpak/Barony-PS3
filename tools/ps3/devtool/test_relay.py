"""Offline relay checks using only ephemeral loopback ports and fake routes."""
from http.client import HTTPConnection
import json
import socket
import threading
import unittest
from unittest.mock import patch

from bridge import Bridge
from dashboard import server
import relay

JOIN = b"JOIN" + b"Player".ljust(44, b"\0") + b"v5.0.2\0\0" + bytes(13)
HELLO = b"SAFE" + bytes(5) + b"HELO\0\0\0\1" + bytes(152)
ACK = b"GOTP" + bytes(5)
HOST = "10.77.0.5"
ROUTE = dict(console="10.1.1.1", source="10.77.0.2", prefix=24, zerotier=True, own=False)


class Routes(unittest.TestCase):
    def test_requires_unicast_numeric_peer(self):
        with patch("relay._routes") as lookup:
            for host in (None, 123, {}, "localhost", "10.1.1.1", "10.1.1.2", "127.0.0.1", "0.0.0.0",
                         "169.254.0.2", "224.0.0.1", "255.255.255.255", "::1", HOST + ":57165"):
                self.assertRaises(relay.RelayError, relay._source, host)
            lookup.assert_not_called()

    def test_both_routes_and_subnet(self):
        with patch("relay._routes", return_value=ROUTE) as lookup:
            self.assertEqual(relay._source(HOST), ROUTE["source"])
            for host in ("10.77.1.3", "10.77.0.0", "10.77.0.255", ROUTE["source"]):
                self.assertRaises(relay.RelayError, relay._source, host)
            for change in (dict(console="10.77.0.2"), dict(zerotier=False), dict(own=True), dict(prefix=33)):
                lookup.return_value = dict(ROUTE, **change)
                self.assertRaises(relay.RelayError, relay._source, HOST)


class LocalRelay(unittest.TestCase):
    def endpoint(self, address="127.0.0.1"):
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(udp.close)
        udp.bind((address, 0))
        udp.settimeout(1)
        return udp

    def setUp(self):
        self.host = self.endpoint()
        self.ps3 = self.endpoint("127.0.0.2")
        self.peer = self.host.getsockname()
        self.dev = self.endpoint("127.0.0.2")
        reserved = self.endpoint()
        self.address = reserved.getsockname()
        reserved.close()
        mock = patch.multiple(relay, PS3=self.dev.getsockname(), LISTEN=self.address,
                              GAME_PORT=self.peer[1], _source=lambda _: "127.0.0.1")
        mock.start()
        self.addCleanup(mock.stop)
        self.game = relay.Relay()
        self.addCleanup(self.game.stop)

    def quiet(self, udp):
        udp.settimeout(.08)
        try:
            self.assertRaises(socket.timeout, udp.recvfrom, 1024)
        finally:
            udp.settimeout(1)

    def join(self, ps3):
        ps3.sendto(JOIN, self.address)
        packet, sender = self.host.recvfrom(1024)
        self.assertEqual(packet, JOIN)
        self.assertEqual(sender[0], "127.0.0.1")
        self.host.sendto(HELLO, sender)
        self.assertEqual(ps3.recvfrom(1024), (HELLO, self.address))
        return sender

    def test_start_join_play_stop_restart(self):
        state = self.game.start(self.peer[0])
        self.assertEqual(state["state"], "Waiting for PS3")
        self.assertRaises(relay.RelayError, self.game.start, self.peer[0])
        self.quiet(self.host)
        sender = self.join(self.ps3)
        packets = (ACK, b"PMOV" + bytes(508), b"SAFE" + bytes(5) + b"DISC\1")
        for data in packets:
            self.ps3.sendto(data, self.address)
            self.assertEqual(self.host.recvfrom(1024), (data, sender))
            self.host.sendto(ACK, sender)
            self.assertEqual(self.ps3.recvfrom(1024), (ACK, self.address))
        state = self.game.snapshot()
        self.assertEqual(state["state"], "Two-way traffic")
        self.assertEqual(state["client_port"], self.ps3.getsockname()[1])
        self.assertEqual((state["up_packets"], state["down_packets"]), (4, 4))
        self.assertEqual(state["up_bytes"], len(JOIN) + sum(map(len, packets)))
        self.assertEqual(state["down_bytes"], len(HELLO) + 3 * len(ACK))
        self.assertFalse(self.game.stop()["running"])
        self.assertEqual(self.game.start(self.peer[0])["up_packets"], 0)
        self.join(self.ps3)

    def test_only_game_peer_can_start_and_receive(self):
        self.game.start(self.peer[0])
        other = self.endpoint()
        other.sendto(JOIN, self.address)
        self.dev.sendto(JOIN, self.address)
        for packet in (ACK, b"SCAN", JOIN[:-1], JOIN.replace(b"5.0.2", b"5.0.1"),
                       JOIN[:56] + b"\4" + JOIN[57:]):
            self.ps3.sendto(packet, self.address)
        self.quiet(self.host)
        self.ps3.sendto(JOIN, self.address)
        data, sender = self.host.recvfrom(1024)
        self.assertEqual(data, JOIN)
        self.assertEqual(self.game.snapshot()["state"], "Waiting for host")
        self.host.sendto(ACK, sender)
        other.sendto(HELLO, sender)
        self.quiet(self.ps3)
        self.host.sendto(HELLO, sender)
        self.assertEqual(self.ps3.recvfrom(1024), (HELLO, self.address))
        other.sendto(ACK, sender)
        self.host.sendto(bytes(513), sender)
        self.ps3.sendto(b"SCAN", self.address)
        self.ps3.sendto(bytes(513), self.address)
        self.quiet(self.ps3)
        self.quiet(self.host)

    def test_new_lobby_replaces_both_ports(self):
        self.game.start(self.peer[0])
        old = self.join(self.ps3)
        new_client = self.endpoint("127.0.0.2")
        new_client.sendto(ACK, self.address)
        self.quiet(self.host)
        new = self.join(new_client)
        self.assertNotEqual(old, new)
        self.ps3.sendto(ACK, self.address)
        self.quiet(self.host)
        self.host.sendto(ACK, new)
        self.assertEqual(new_client.recvfrom(1024), (ACK, self.address))
        self.quiet(self.ps3)

    def test_reused_port_and_old_reply_in_same_select_batch(self):
        # Deterministically present the old socket as ready alongside a new JOIN.
        select = relay.select.select
        def simultaneous(sockets, *args):
            ready, _, _ = select(sockets, *args)
            if sockets[0] in ready:
                return sockets, [], []
            return ready, [], []
        with patch("relay.select.select", simultaneous):
            self.game.start(self.peer[0])
            old = self.join(self.ps3)
            self.ps3.sendto(JOIN, self.address)
            packet, new = self.host.recvfrom(1024)
            self.assertEqual(packet, JOIN)
            self.assertNotEqual(old, new)
            self.host.sendto(ACK, new)
            self.quiet(self.ps3)
            self.assertEqual(self.game.snapshot()["state"], "Waiting for host")
            self.host.sendto(HELLO, new)
            self.assertEqual(self.ps3.recvfrom(1024), (HELLO, self.address))

    def test_conflict_releases_port(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as busy:
            busy.bind(self.address)
            self.assertRaises(relay.RelayError, self.game.start, self.peer[0])
            self.assertFalse(self.game.snapshot()["running"])
        with patch("relay._socket", side_effect=[relay._socket(self.address), OSError()]):
            self.assertRaises(relay.RelayError, self.game.start, self.peer[0])
        self.assertTrue(self.game.start(self.peer[0])["running"])

    def test_http_controls_independent_of_telemetry(self):
        bridge = Bridge()
        with server(bridge, 0) as http:
            http.relay = self.game
            listener = threading.Thread(target=http.serve_forever, args=(.05,))
            listener.start()
            def request(body=None, **overrides):
                headers = {"Origin": "http://" + http.authority, "Content-Type": "application/json",
                           "X-Barony-Token": http.token, **overrides}
                conn = HTTPConnection(*http.server_address, timeout=3)
                try:
                    conn.request("POST" if body else "GET", "/api/relay",
                                 json.dumps(body) if body else None, headers)
                    res = conn.getresponse()
                    return res.status, json.loads(res.read())
                finally:
                    conn.close()
            try:
                start = {"action": "start", "host": self.peer[0]}
                self.assertFalse(request()[1]["running"])
                self.assertEqual(request(start, Origin="null")[0], 403)
                self.assertEqual(request(start, **{"X-Barony-Token": ""})[0], 403)
                self.assertEqual(request(dict(start, port=57168))[0], 400)
                bridge.demo = True
                self.assertEqual(request(start)[0], 409)
                bridge.demo = False
                self.assertTrue(request(start)[1]["running"])
                self.join(self.ps3)
                self.assertEqual(request()[1]["down_packets"], 1)
                self.assertFalse(request({"action": "stop"})[1]["running"])
                self.assertFalse(bridge.history)
            finally:
                http.shutdown()
                listener.join(2)
