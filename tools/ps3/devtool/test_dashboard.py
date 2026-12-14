"""Offline tests. HTTP uses ephemeral loopback. UDP uses an in-memory stand-in."""
from http.client import HTTPConnection
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import threading
import time
import unittest
from unittest.mock import patch

from bridge import Bridge, COMMANDS, MAX_UINT, PC, PS3, RANGES, live, parse, validate
from dashboard import server
from demo import sample, simulate

SESSION = "fedcba9876543210"


def packet(seq=1, kind="stats", session=SESSION, **extra):
    fields = sample(seq) if kind == "stats" else {}
    fields.update(v=1, seq=seq, type=kind, session=session)
    fields.update(extra)
    return json.dumps(fields, ensure_ascii=False).encode()


class Protocol(unittest.TestCase):
    def setUp(self):
        self.bridge = Bridge()
        self.outbox = []
        self.bridge.send = self.outbox.append

    def test_argument_grammar(self):
        for name in COMMANDS.keys() - RANGES.keys():
            self.assertEqual(validate(name), name)
        for name, (lo, hi) in RANGES.items():
            for value in (lo, hi):
                self.assertEqual(validate(f"{name} {value}"), name)
            for value in (lo - 1, hi + 1):
                self.assertRaises(ValueError, validate, f"{name} {value}")
        for value in ("", "/", "status", " /status", "/status ", "/STATUS", "/status\n", "/heal 1",
                      "/showfps\r\n/status", "/ping", "/god;quit", "/mana\0", "/fps  60",
                      "/fps 060", "/fps ６０", "/fps +60", "/fps 6e1", "/fov", "/crosshair 1 1",
                      "/status" + " " * 94, None, {}):
            self.assertRaises(ValueError, validate, value)

    def test_bad_packets(self):
        for raw in (b"", b"\xff", b"null", b"[]", b"A"*1300, packet(0), packet(-1),
                    packet(1, session="FEDCBA9876543210"), packet(1, v=True),
                    packet(1, fps=float("inf")), packet(1, ms=-1), packet(1, frame=True),
                    packet(1, state="unknown"), packet(1, xdr_free=MAX_UINT),
                    packet(1, "reply", ok=1, id=1, text="bad"), packet(1, "log", text=[])):
            self.assertIsNone(parse(raw))
        self.assertNotIn("spu_jobs", parse(packet(spu_jobs=None)))

    def test_peer_order_and_derivatives(self):
        b = self.bridge
        for peer in (("127.0.0.1", PS3[1]), (PS3[0], 1), PC):
            b.receive(packet(), peer)
        self.assertFalse(b.stats)
        b.receive(packet(1, "log", text="Early boot\nmessage"), PS3)
        self.assertIn(b"Early boot message", b.export())
        self.assertFalse(b.snapshot(0)["online"])
        b.receive(packet(2), PS3)
        b.receive(packet(4), PS3)
        b.receive(packet(3), PS3)
        b.receive(packet(4, "log", text="duplicate"), PS3)
        self.assertEqual(b.stats["seq"], 4)
        self.assertEqual(b.stats["draws_per_frame"], 1382)
        self.assertNotIn(b"duplicate", b.export())
        b.receive(packet(5, draws=1), PS3)
        self.assertNotIn("draws_per_frame", b.stats)
        b.received -= 3
        self.assertFalse(b.snapshot(0)["online"])
        self.assertRaises(ValueError, b.command, SESSION, "/status")
        self.assertFalse(self.outbox)

    def test_one_send_and_reply(self):
        b = self.bridge
        b.receive(packet(), PS3)
        b.command_id = MAX_UINT
        ident = b.command(SESSION, "/fov 100")
        self.assertEqual(ident, MAX_UINT)
        self.assertEqual(b.command_id, 1)
        self.assertEqual(self.outbox, [f"CMD {SESSION} {ident} /fov 100".encode()])
        self.assertRaises(ValueError, b.command, SESSION, "/status")
        b.receive(packet(2, "reply", id=1, ok=True, text="wrong id"), PS3)
        self.assertIn(ident, b.pending)
        b.receive(packet(3, "reply", id=ident, ok=False, text="Unavailable"), PS3)
        self.assertFalse(b.pending)
        self.assertEqual(b.results[-1]["kind"], "error")

    def test_timeout_and_restart(self):
        b = self.bridge
        b.receive(packet(), PS3)
        ident = b.command(SESSION, "/status")
        b.receive(packet(2, "reply", id=ident, ok=True, text="late"), PS3, time.monotonic()+6)
        self.assertEqual(b.results[-1]["kind"], "timeout")
        self.assertEqual(len(self.outbox), 1)
        replacement = "0000000000000001"
        b.receive(packet(1, session=replacement), PS3)
        b.receive(packet(3), PS3)
        self.assertEqual(b.stats["session"], replacement)
        self.assertEqual(len(b.samples), 1)
        self.assertRaises(ValueError, b.command, SESSION, "/status")

    def test_state_gates(self):
        b = self.bridge
        for seq, fields in enumerate(({"state":"paused"}, {"hp":0}, {"cheats":0}, {"state":"loading"}), 1):
            b.receive(packet(seq, **fields), PS3)
            self.assertRaises(ValueError, b.command, SESSION, "/heal")
        self.assertRaises(ValueError, b.command, SESSION, "/showfps")
        self.assertFalse(self.outbox)
        b.command(SESSION, "/status")
        self.assertEqual(len(self.outbox), 1)

    def test_udp_adapter_without_network(self):
        stop = threading.Event()
        with patch("bridge.socket.socket") as factory:
            udp = factory.return_value.__enter__.return_value
            def receive(_):
                stop.set()
                return packet(), PS3
            udp.recvfrom.side_effect = receive
            live(self.bridge, stop)
            udp.bind.assert_called_once_with(PC)
            udp.sendto.assert_called_once_with(b"HELLO 1", PS3)
            self.bridge.command(SESSION, "/status")
            self.assertEqual(udp.sendto.call_args.args[1], PS3)


class LocalDashboard(unittest.TestCase):
    def test_one_dashboard_per_port(self):
        with server(Bridge(demo=True), 0) as first:
            with self.assertRaises(OSError):
                with server(Bridge(demo=True), first.server_port):
                    self.fail("second dashboard accepted the same port")

    def test_refresh_without_restarting(self):
        bridge = Bridge(demo=True)
        bridge.log("game", "Keep this message")
        with TemporaryDirectory() as folder, patch("dashboard.ROOT", Path(folder)), server(bridge, 0) as http:
            css = Path(folder) / "dashboard.css"
            listener = threading.Thread(target=http.serve_forever)
            listener.start()
            def get(path):
                conn = HTTPConnection(*http.server_address, timeout=3)
                try:
                    conn.request("GET", path)
                    response = conn.getresponse()
                    return response.status, response.read()
                finally:
                    conn.close()
            try:
                for version in (b"first", b"second"):
                    css.write_bytes(version)
                    self.assertEqual(get("/dashboard.css"), (200, version))
                css.unlink()
                self.assertEqual(get("/dashboard.css")[0], 503)
                self.assertIn(b"Keep this message", get("/api/log")[1])
            finally:
                http.shutdown()
                listener.join(2)

    def test_demo(self):
        stop = threading.Event()
        bridge = Bridge(demo=True)
        with server(bridge, 0) as http:
            self.assertEqual(http.server_address[0], "127.0.0.1")
            worker = threading.Thread(target=simulate, args=(bridge, stop))
            listener = threading.Thread(target=http.serve_forever)
            worker.start()
            listener.start()
            def request(path, **headers):
                conn = HTTPConnection(*http.server_address, timeout=3)
                try:
                    if path == "/api/command":
                        body = json.dumps({"session":bridge.session, "command":"/status"})
                        conn.request("POST", path, body, headers)
                    else:
                        conn.request("GET", path, headers=headers)
                    response = conn.getresponse()
                    return response.status, response.read()
                finally:
                    conn.close()
            try:
                self.assertEqual(request("/")[0], 200)
                self.assertEqual(request("/bridge.py")[0], 404)
                self.assertEqual(request("/api/config", Host="invalid.local")[0], 403)
                self.assertEqual(request("/api/config", **{"Sec-Fetch-Site":"cross-site"})[0], 403)
                cfg = json.loads(request("/api/config")[1])
                self.assertTrue(cfg["demo"])
                state = json.loads(request("/api/state?after=0")[1])
                self.assertTrue(state["online"])
                self.assertGreater(len(state["samples"]), 100)
                post = {"Origin":"http://"+http.authority, "Content-Type":"application/json",
                        "X-Barony-Token":cfg["token"]}
                for key in post:
                    bad = dict(post)
                    del bad[key]
                    self.assertGreaterEqual(request("/api/command", **bad)[0], 400)
                self.assertEqual(request("/api/command", **dict(post, Origin="null"))[0], 403)
                self.assertEqual(request("/api/command", **post)[0], 202)
                for _ in range(40):
                    if bridge.results:
                        break
                    time.sleep(.05)
                self.assertEqual(bridge.results[-1]["kind"], "ok")
                status, log = request("/api/log")
                self.assertEqual(status, 200)
                self.assertIn(b"SIMULATED", log)
                self.assertIn(b"/status", log)
            finally:
                stop.set()
                http.shutdown()
                worker.join(2)
                listener.join(2)


if __name__ == "__main__":
    unittest.main()
