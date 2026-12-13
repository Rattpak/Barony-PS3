"""In-memory regression tests for telemetry incidents and optional bridge features."""
from datetime import datetime
import json
import unittest
from unittest.mock import patch

from bridge import Bridge, PS3, parse, validate

SESSION = "0123456789abcdef"


def packet(seq, **fields):
    msg = dict(v=1, session=SESSION, seq=seq, type="stats", frame=seq * 20, state="playing",
               map="The Mines", level=3, seed=46, drops=0, fps=30, ms=33, max_ms=40,
               xdr_free=32, xdr_total=64)
    msg.update(fields)
    return json.dumps(msg).encode()


class Telemetry(unittest.TestCase):
    def setUp(self):
        self.now = 1000.0
        clock = patch("bridge.time.monotonic", side_effect=lambda: self.now)
        clock.start()
        self.addCleanup(clock.stop)
        self.bridge = Bridge()
        self.sent = []
        self.bridge.send = self.sent.append

    def update(self, seq, dt=.5, **fields):
        self.now += dt
        self.bridge.receive(packet(seq, **fields), PS3)

    def test_frame_threshold_and_event_metadata(self):
        self.update(1, max_ms=100)
        self.update(2, max_ms=100.001, drops=3)
        self.now += 1.25
        state = self.bridge.snapshot(0)
        self.assertEqual(state["hitch_count"], 1)
        event, = state["hitches"]
        self.assertEqual(set(event), {"age", "time", "ms", "kind", "frame", "text"})
        self.assertEqual((event["age"], event["kind"], event["ms"], event["frame"]), (1.25, "frame", 100.001, 40))
        self.assertIsInstance(datetime.fromisoformat(event["time"]), datetime)
        row = state["events"][-1]
        self.assertEqual((row["kind"], row["time"], row["text"]), ("hitch", event["time"], event["text"]))
        for detail in ("100.001 ms", "frame 40", "The Mines", "level 3", "drops 3"):
            self.assertIn(detail, event["text"])
        self.assertIn(b"HITCH", self.bridge.export())
        current = self.bridge.snapshot(state["cursor"])
        self.assertEqual(current["events"], [])
        self.assertEqual(current["hitches"], state["hitches"])

    def test_nonplay_and_transition_gaps(self):
        for n, state in enumerate(("starting", "loading", "menu", "paused"), 1):
            self.update(n, state=state, max_ms=800)
        self.assertEqual(self.bridge.snapshot(0)["hitches"], [])
        self.update(5, dt=3, state="loading", max_ms=2700, map="", level=-1)
        event, = self.bridge.snapshot(0)["hitches"]
        self.assertEqual((event["kind"], event["ms"]), ("gap", 3000.0))
        self.assertIn("paused → loading", event["text"])
        self.assertNotIn("Slowest frame", event["text"])
        self.assertNotIn("level -1", event["text"])

    def test_gap_needs_fresh_stats_and_is_not_a_measured_frame(self):
        self.update(1)
        self.update(2, dt=2.999)
        self.update(3, dt=2, type="log", text="Game active")
        self.update(2, dt=.5, max_ms=200)  # stale
        self.now += .5
        state = self.bridge.snapshot(0)
        self.assertFalse(state["online"])
        self.assertEqual(state["hitch_count"], 0)
        self.update(5, dt=0)
        self.update(4, max_ms=220)  # out of order
        event, = self.bridge.snapshot(0)["hitches"]
        self.assertEqual((event["kind"], event["ms"]), ("gap", 3000.0))
        self.assertIsInstance(event["ms"], float)
        self.assertIn("possible hitch or link interruption", event["text"])
        self.assertIn("3.000 s", event["text"])

    def test_overlapping_frame_and_gap_count_once(self):
        self.update(1)
        self.update(2, dt=4.25, max_ms=193, drops=7)
        state = self.bridge.snapshot(0)
        event, = state["hitches"]
        self.assertEqual(state["hitch_count"], 1)
        self.assertEqual((event["kind"], event["ms"]), ("frame", 193.0))
        self.assertIsInstance(event["ms"], float)
        self.assertIn("193.000 ms", event["text"])
        self.assertIn("Telemetry gap 4.250 s", event["text"])
        self.assertEqual(sum(row["kind"] == "hitch" for row in state["events"]), 1)

    def test_restart_resets_incidents_but_preserves_log(self):
        self.update(1, max_ms=250)
        self.update(1, dt=8, session="1111111111111111")
        self.update(2, max_ms=600)  # retired session
        state = self.bridge.snapshot(0)
        self.assertEqual((state["hitch_count"], state["hitches"]), (0, []))
        self.assertIn(b"250.000 ms", self.bridge.export())

    def test_bound_and_order(self):
        for n in range(1, 151):
            self.update(n, max_ms=125)
        state = self.bridge.snapshot(0)
        self.assertEqual(state["hitch_count"], 150)
        self.assertEqual([e["frame"] for e in state["hitches"]], [20*n for n in range(23, 151)])
        self.assertEqual([e["age"] for e in state["hitches"]], [n/2 for n in reversed(range(128))])

    def test_optional_flags_and_command_grammar(self):
        for key in ("cheats_control", "screenshot", "xmb"):
            self.assertNotIn(key, parse(packet(1)))
            for value in (0, 1, False, True):
                self.assertIs(parse(packet(1, **{key:value}))[key], bool(value))
            for bad in ("1", 1.0, None, 2):
                self.assertNotIn(key, parse(packet(1, **{key:bad})))
        for command in ("/cheats", "/cheats 2", "/cheats 00", "/cheats -1", "/cheats  1", "/cheats 1\n"):
            self.assertRaises(ValueError, validate, command)

    def test_xmb_only_for_ready_supported_builds(self):
        self.update(1)
        self.assertRaises(ValueError, self.bridge.command, SESSION, "/xmb")
        self.update(2, xmb=True, state="loading")
        self.assertRaises(ValueError, self.bridge.command, SESSION, "/xmb")
        for i, state in enumerate(("menu", "playing", "paused"), 3):
            self.update(i, xmb=True, state=state)
            self.assertRaises(ValueError, self.bridge.command, SESSION, "/xmb force")
            self.bridge.command(SESSION, "/xmb")
        self.assertEqual([x.split(b" ", 3)[-1] for x in self.sent], [b"/xmb"] * 3)

    def test_local_capability_gate_does_not_require_cheats_already_on(self):
        self.update(1)
        self.assertRaises(ValueError, self.bridge.command, SESSION, "/cheats 1")
        self.update(2, cheats_control=0, cheats=1)
        self.assertRaises(ValueError, self.bridge.command, SESSION, "/cheats 0")
        self.update(3, cheats_control=True, cheats=False)
        self.bridge.command(SESSION, "/cheats 1")
        self.update(4, cheats_control=1, cheats=1)
        self.bridge.command(SESSION, "/cheats 0")
        self.update(5, cheats=1)  # capability missing in latest sample
        self.assertRaises(ValueError, self.bridge.command, SESSION, "/cheats 0")
        self.assertEqual([wire.split(b" ", 3)[3] for wire in self.sent], [b"/cheats 1", b"/cheats 0"])


if __name__ == "__main__":
    unittest.main()
