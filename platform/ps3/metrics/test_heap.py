"""Replay synthetic memory checkpoints without connecting to a console."""
import json
import unittest

import heap


ID = dict(run="0123456789abcdef", build="test-Debug", scenario="soak", seed=371970)


def trace():
    lines = []
    for i in range(12):
        event = dict(ID, tick=i, result="PASS")
        event.update(stage="soak_ready", detail=f"cy={i} slot={i} active=300000")
        lines.append("BNY " + json.dumps(event))
        event.update(stage="progress", detail=f"available={5000 - i} local=16384 errors=0")
        lines.append("BNY " + json.dumps(event))
        lines.append(f"BNY_HEAP 1 {ID['run']} progress {i} {5000 - i} "
                     f"1000 {600 + i} {400 - i} 15 {200 - i}\n")
    return lines


class Heap(unittest.TestCase):
    def test_cycles(self):
        report = heap.analyze(trace(), ID)
        self.assertEqual(report["samples"], 12)
        self.assertEqual(report["minimum_xdr_available"], 4989)
        self.assertEqual(report["peak"]["live"], 611)
        self.assertEqual(report["peak"]["free_below_top"], 200)
        self.assertEqual(report["warm_delta"], dict(arena=0, live=7, free=-7, chunks=0,
                                                     top=-7, available=-7, free_below_top=0))

    def test_nonsoak(self):
        info = dict(ID, scenario="floor")
        start = dict(info, tick=0, stage="memory", result="PASS", detail="available=123 errors=0")
        lines = ["BNY " + json.dumps(start), "BNY_DRAW f=1",
                 "BNY_HEAP 1 0123456789abcdef memory 0 123 0 0 0 1 0\n"]
        report = heap.analyze(lines, info)
        self.assertEqual(report["samples"], 1)
        self.assertNotIn("warm_delta", report)

    def test_refuse_changed_lines(self):
        for index, old, new in (
            (0, "cy=0", "cy=1"), (1, "test-Debug", "old-Debug"), (1, "PASS", "FAIL"),
            (2, "HEAP 1", "HEAP 0"), (2, ID["run"], "0" * 16),
            (2, "progress 0", "progress 1"), (2, "progress", "settings"),
            (2, "5000", "4999"), (2, "1000", "1001"), (2, "200", "401"),
            (2, " 15 ", " -1 "), (2, "200", "200 201"),
        ):
            with self.subTest(old=old, new=new):
                lines = trace()
                lines[index] = lines[index].replace(old, new)
                with self.assertRaises(ValueError):
                    heap.analyze(lines, ID)

    def test_missing_duplicate_or_stale(self):
        lines = trace()
        for bad in ([], lines[:-1], lines[:-3], lines[:3] + lines[2:], lines[2:], lines[1:]):
            with self.assertRaises(ValueError):
                heap.analyze(bad, ID)


if __name__ == "__main__":
    unittest.main()
