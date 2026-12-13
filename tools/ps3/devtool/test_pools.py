"""Run pool accounting and warning checks without opening a socket."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from bridge import Bridge, DEFAULT_LIMITS, MIB, POOLS, PS3, XDR_COUNTERS, parse
from demo import sample


def packet(n, **fields):
    msg = dict(v=1, session="0123456789abcdef", type="stats", seq=n, **sample(n))
    msg.update(fields)
    return json.dumps(msg).encode()


class Pools(unittest.TestCase):
    def setUp(self):
        self.b = Bridge()
        self.b.send = lambda _: self.fail("Pool tracking must remain passive")
        self.seq = 0
        self.now = 0

    def update(self, size, dt=.5, **fields):
        self.seq += 1
        self.now += dt
        wire = packet(self.seq, pools={"images": size}, **fields)
        self.b.receive(wire, PS3, self.now)
        rows = self.b.snapshot(0)["pools"]
        return rows[0] if rows else None

    def warnings(self):
        return [r["text"] for r in self.b.history if r["kind"] == "warn"]

    def test_legacy_and_invalid_counters(self):
        msg = json.loads(packet(1))
        del msg["pools"]
        self.b.receive(json.dumps(msg).encode(), PS3, self.now)
        self.assertEqual(self.b.snapshot(0)["pools"], [])
        self.assertEqual(self.b.stats["frame"], 14)
        for value in (None, [], "x", 3, {}, {"unknown": 1, "rother": 4, "other": 10}):
            self.assertNotIn("pools", parse(packet(1, pools=value)))
        for value in (None, -1, True, 1.5, "2", [], {}, 256*MIB + 1):
            fields = dict(images=value, text=0, unknown=5)
            self.assertEqual(parse(packet(1, pools=fields))["pools"], {"text": 0})

    def test_derived_totals_must_reconcile(self):
        wire = packet(1)
        self.assertLess(len(wire), 1300)
        self.b.receive(wire, PS3, self.now)
        state = self.b.snapshot(0)
        rows = {p["id"]: p for p in state["pools"]}
        self.assertEqual(rows.keys(), POOLS.keys())
        stats = state["stats"]
        for space, expected in (("XDR", stats["xdr_total"] - stats["xdr_free"]), ("RSX", stats["textures"])):
            self.assertEqual(sum(p["bytes"] for p in rows.values() if p["space"] == space), expected)
        self.assertEqual(rows["text"]["warn"], 6*MIB)
        self.assertIsNone(rows["saves"]["warn"])
        self.assertIsNone(rows["other"]["warn"])
        self.assertIn(b"Pools", self.b.export())
        self.assertIn(b"map=49152", self.b.export())
        values = {k: MIB for k in XDR_COUNTERS}
        for fields in (dict(xdr_total=2*MIB, xdr_free=0), dict(xdr_total=0, xdr_free=0),
                       dict(xdr_total=512*MIB, xdr_free=MIB)):
            self.assertNotIn("other", parse(packet(2, pools=values, **fields))["pools"])
        del values["names"]
        self.assertNotIn("other", parse(packet(2, pools=values))["pools"])
        for total in (None, 2, 600*MIB, -1):
            self.assertNotIn("rother", parse(packet(2, textures=total))["pools"])
        self.assertNotIn("rother", parse(packet(2, pools={"rimages": 100}))["pools"])

    def test_floor_baselines_and_session_peaks(self):
        self.assertIsNone(self.update(400, state="menu")["delta"])
        first = self.update(200)
        self.assertEqual((first["peak"], first["delta"]), (400, 0))
        self.assertEqual(self.update(150, state="paused")["delta"], -50)
        self.assertEqual(self.update(250)["delta"], 50)
        self.assertEqual(first["bytes"], 200)
        self.assertIsNone(self.update(100, state="loading")["delta"])
        self.assertEqual(self.update(190)["delta"], 0)
        self.assertEqual(self.update(150, level=4)["delta"], 0)
        self.assertEqual(self.update(40, level=4, secret=True)["delta"], 0)
        self.assertEqual(self.update(450, level=4, secret=True, seed=4)["delta"], 0)
        self.assertEqual(self.b.export().count(b"Pools "), 5)
        row = self.update(90, session="1111111111111111", seq=1)
        self.assertEqual((row["peak"], row["delta"]), (90, 0))
        self.assertEqual(self.update(1000)["peak"], 90)  # retired session

    def test_only_sustained_high_values_trigger_and_rearm(self):
        size = 15*MIB
        for i in range(3):
            self.update(size, state="loading")
        self.update(size)
        self.update(size)
        self.update(size, dt=4)
        self.update(size)
        self.assertIsNone(self.update(None))
        self.update(size)
        self.update(size)
        self.update(size, level=4)
        self.update(size, level=4, seq=9)  # stale
        self.assertFalse(self.update(size, level=4)["alert"])
        self.assertFalse(self.warnings())
        self.assertTrue(self.update(size, level=4, state="paused")["alert"])
        warning, = self.warnings()
        for field in ("XDR", "images", "level 4", f"frame {self.seq * 14}", "15728640 bytes"):
            self.assertIn(field, warning)
        for size_mib in (16, 14, 15, 16, 17):
            self.assertTrue(self.update(size_mib*MIB, level=4)["alert"])
        self.assertEqual(len(self.warnings()), 1)
        self.assertFalse(self.update(13*MIB, level=4)["alert"])
        for i in range(3):
            self.update(size, level=4)
        self.assertEqual(len(self.warnings()), 2)
        self.assertFalse(self.update(size, session="2222222222222222", seq=1)["alert"])

    def test_limits_are_optional_and_validated_as_a_unit(self):
        with TemporaryDirectory() as temp:
            path = Path(temp) / "pool_limits.json"
            self.b.load_limits(path)
            self.assertFalse(self.warnings())
            path.write_text('{"images":0.5,"text":null}', encoding="utf-8-sig")
            self.b.load_limits(path)
            self.assertIsNone(self.b.limits["text"])
            for i in range(3):
                self.update(MIB // 2)
            self.assertEqual(len(self.warnings()), 1)
            self.assertIn("0.5 MiB", self.warnings()[0])
            for invalid in ("[]", "{", '{"fake": 1}', '{"images": 1,"text": -4}',
                            '{"text": true}', '{"text": 257}', '{"text": NaN}', '{"text": 0}'):
                path.write_text(invalid, encoding="utf-8")
                self.b.load_limits(path)
                self.assertEqual(self.b.limits, DEFAULT_LIMITS)
                self.assertIn("Ignored pool_limits.json", self.warnings()[-1])

    def test_low_xdr_also_exports_breakdown_without_duplicating_floor(self):
        for n, free in enumerate((30, 22, 22, 22, 12, 5, 5), 1):
            self.b.receive(packet(n, xdr_free=free*MIB), PS3, n*.5)
        lines = [r["text"] for r in self.b.history if r["text"].startswith("Pools ")]
        self.assertEqual(len(lines), 4)
        for line, frame in zip(lines, (14, 56, 70, 84)):
            self.assertIn(f"frame {frame} ", line)
            self.assertIn("entities=", line)
            self.assertIn("rother=", line)


if __name__ == "__main__":
    unittest.main()
