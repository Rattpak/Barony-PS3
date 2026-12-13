"""Replay memory counters locally, without a network connection."""
import json
import unittest

from bridge import Bridge, MIB, PS3


class MemoryLog(unittest.TestCase):
    def setUp(self):
        self.bridge = Bridge()
        self.bridge.send = lambda _: self.fail("Diagnostics must remain passive")
        self.seq = 0
        self.now = 0

    def sample(self, free, dt=.5, **fields):
        self.seq += 1
        self.now += dt
        msg = dict(v=1, session="0123456789abcdef", type="stats", seq=self.seq,
                   map="The Swamp", seed=77, level=7, state="playing", drops=0,
                   frame=30*self.seq, fps=60, ms=16.67, max_ms=20,
                   xdr_free=free*MIB, xdr_total=209*MIB, rsx_used=81*MIB)
        msg.update(fields)
        self.bridge.receive(json.dumps(msg).encode(), PS3, self.now)

    def events(self):
        return [r for r in self.bridge.history if "XDR" in r["text"]]

    def test_floor_identity_and_export(self):
        self.sample(30, state="menu")
        self.sample(30, state="loading", level=-1)
        self.sample(30)
        self.sample(30, state="paused")
        self.sample(30, state="loading", level=-1)
        self.sample(28, level=8)
        self.sample(28, level=8, secret=True)
        self.sample(28, level=8, secret=True, seed=78, rsx_used=None)
        self.assertEqual(len(self.events()), 4)
        data = self.bridge.export().decode()
        self.assertIn("level 7 · frame 90 · XDR free 30.00 MiB", data)
        self.assertIn("RSX used 81.00 MiB", data)
        self.assertIn("level 8 secret", data)
        self.assertIn("RSX used unavailable", data)
        self.assertEqual(self.bridge.hitch_count, 0)

    def test_only_sustained_new_lows(self):
        for free in (45, 37, 36, 38, 37, 37):
            self.sample(free)
        self.sample(37, seq=4)  # old packet
        self.assertEqual(len(self.events()), 1)
        self.sample(37, state="paused")
        self.assertIn("New low", self.events()[-1]["text"])
        for free in (45, 37, 37, 37, 29, 29):
            self.sample(free)
        self.sample(29, dt=4)
        self.assertEqual(len(self.events()), 2)
        self.sample(29)
        self.sample(29)
        self.assertEqual(len(self.events()), 3)
        self.assertEqual(self.bridge.hitch_count, 1)

    def test_alerts_once_and_immediate_even_when_loading(self):
        self.sample(32)
        self.sample(12, state="loading", level=-1)
        self.sample(12)
        self.sample(5, level=8, max_ms=107)
        self.assertEqual(self.bridge.history[-1]["kind"], "hitch")
        for free in (17, 12, 5, 0, 0):
            self.sample(free, level=8)
        rows = [r for r in self.events() if r["kind"] == "warn"]
        self.assertEqual(len(rows), 2)
        self.assertIn("Low XDR", rows[0]["text"])
        self.assertIn("Critical XDR", rows[1]["text"])
        self.assertIn("level 8", rows[1]["text"])
        self.assertEqual(len(self.bridge.results), 0)
        self.sample(5, session="1111111111111111", seq=1)
        self.assertEqual(self.bridge.export().count(b"Critical XDR"), 2)

    def test_invalid_totals_and_large_drop(self):
        self.sample(0, xdr_total=0)
        self.sample(0, xdr_total=64, xdr_free=32)
        self.assertFalse(self.events())
        self.sample(0, xdr_free=280*1024)
        row, = self.events()
        self.assertEqual(row["kind"], "warn")
        self.assertIn("Critical XDR", row["text"])
        self.assertIn("286720 bytes", row["text"])


if __name__ == "__main__":
    unittest.main()
