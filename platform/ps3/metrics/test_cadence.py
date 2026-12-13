"""Synthetic completed-flip checks. No DEX, assets or saved traces required."""
from types import SimpleNamespace
import unittest

import cadence


def frames(n=180):
    return [SimpleNamespace(frame=f, phase="active", tick=f, tick_delta=1) for f in range(1, n+1)]


def marker(f, us):
    return cadence.Marker(f, f, f+1, f, us, f, f-1, 0, 0, 0, f*3000, f*120, f, f*50)


class Cadence(unittest.TestCase):
    def test_weighting_and_invalid_sample(self):
        samples = frames()
        marks = [marker(60, 1_000_000), marker(120, 2_000_000),
                 marker(180, 4_000_000)._replace(single=119, double=59, invalid=1, blank=240)]
        report = cadence.analyze(marks, samples, [("active", 0)]*180)
        active = report["phases"]["active"]
        self.assertEqual(active["fps"], 40)
        self.assertEqual(active["invalid"], 1)
        self.assertEqual(active["vblanks"], 180)
        self.assertEqual(active["blocked_us_per_flip"], 120)
        self.assertEqual(len(report["sections"]), 1)

    def test_boundaries(self):
        for frame in [59, 60, 89, 119, 120]:
            samples = frames()
            samples[frame-1].phase = "capture"
            labels = list(cadence.phases(samples, [], "quiet"))
            with self.assertRaises(ValueError):
                cadence.analyze([marker(60, 1), marker(120, 1_000_001)], samples, labels)
        for bad in [marker(180, 3_000_000), marker(120, 0),
                    marker(120, 3_000_000)._replace(done=121)]:
            with self.assertRaises(ValueError):
                cadence.analyze([marker(60, 1_000_000), bad], frames(), [("active", 0)]*180)

    def test_battle_legs(self):
        samples = frames(240)
        events = [dict(tick=t, stage=name) for t, name in
                  [(2, "walk_start"), (122, "walk_ladder"), (141, "walk_start"), (240, "walk_ladder")]]
        labels = list(cadence.phases(samples, events, "battle"))
        stats = cadence.analyze([marker(i, 17000*i) for i in range(60, 241, 60)], samples, labels)
        self.assertEqual([s["leg"] for s in stats["sections"]], [1, 2])
        self.assertEqual(stats["phases"]["travel"]["completed"], 120)

    def test_native_encounter(self):
        samples = frames(240)
        events = [dict(tick=t, stage=name) for t, name in
                  [(2, "walk_start"), (81, "walk_ladder"),
                   (103, "survival_ready"), (220, "survival_death")]]
        labels = list(cadence.phases(samples, events, "nativedeath"))
        self.assertEqual(labels[102], ("active", 0))
        self.assertEqual(labels[103], ("encounter", 0))
        self.assertEqual(labels[219], ("encounter", 0))
        self.assertEqual(labels[220], ("active", 0))
        report = cadence.analyze([marker(i, 17000*i) for i in range(60,241,60)], samples, labels)
        self.assertEqual(report["phases"]["encounter"]["completed"], 60)

    def test_identity_and_drain(self):
        line = ("BNY_FLIP f=60 t=60 sent=61 done=60 stamp=1000000 blank=60 "
                "cadence=59,0,0,0 age=1000 wait=800 wraps=1 fifo=100")
        end = "BNY_FLIP drained=61 completed=61"
        self.assertEqual(cadence.markers([line, end], frames())[1], 61)
        for invalid in [[line], [line, line, end], [line.replace("t=60 ", "t=51 "), end],
                        [line, "BNY_FLIP drained=61 completed=60"]]:
            with self.assertRaises(ValueError):
                cadence.markers(invalid, frames())


if __name__ == "__main__":
    unittest.main()
