import unittest

import route
from summary import Sample


def sample(frame, tick, phase="active", us=20000, delta=1):
    return Sample(frame, phase, us, 10, tick, 1, 1, 1, 0, 0, 8, 8, 10, 128, delta)


class Route(unittest.TestCase):
    def setUp(self):
        self.frames = [sample(1, 1, "menu"), sample(2, 0, delta=None),
                       sample(3, 1, "capture", 6000000), sample(4, 2, us=400000),
                       sample(5, 3), sample(6, 4, "loading", 1000000), sample(7, 5)]
        self.events = [dict(tick=t, stage="walk_" + stage, detail=f"level={level} hp=42")
                       for stage, t, level in (("start", 0, 2), ("ladder", 3, 2), ("floor", 5, 3))]
        self.header = {"xdr_total": 256, "rsx_capacity": 128}

    def test_boundaries(self):
        r = route.windows(self.frames, self.events, self.header)
        self.assertEqual(r["capture_seconds"], 6)
        self.assertEqual(r["travel"]["frames"], 2)
        self.assertEqual(r["travel"]["frame_ms"]["max"], 400)
        self.assertEqual(r["transition"]["seconds"], 1.02)

    def test_detour(self):
        events = []
        for start, end in zip(("0", "1", "2", "s3"), ("1", "2", "s3", "3")):
            for stage, point in zip(("start", "ladder", "floor"), (start, start, end)):
                detail = f"level={point[-1]} s={int(point.startswith('s'))}"
                events.append(dict(stage="walk_" + stage, tick=len(events), detail=detail))
        frames = [sample(i + 1, i) for i in range(len(events))]
        trips = route.windows(frames, events, self.header, detour=True)["trips"]
        self.assertTrue(trips[2]["to_secret"] and trips[3]["from_secret"])
        self.assertFalse(trips[3]["to_secret"])
        for bad in ("level=3 s=1", "level=4 s=0", "level=3 ps=1"):
            events[-1]["detail"] = bad
            with self.assertRaises(ValueError):
                route.windows(frames, events, self.header, detour=True)

    def test_combat(self):
        order = ("ready", "cast", "hit", "death")
        events = [dict(tick=i, stage="survival_" + e) for i, e in enumerate(order)]
        frames = self.frames[:5] + [sample(6, 0, delta=None), sample(7, 1)]
        result = route.combat(frames, events, self.header)
        self.assertEqual(result["capture_seconds"], 6)
        self.assertEqual(result["encounter"]["frames"], 2)
        self.assertEqual(result["encounter"]["frame_ms"]["max"], 400)
        checked = route.combat(frames, events, self.header, (3, 0))
        self.assertEqual(checked["cold_check_interval"], dict(frame=4, ms=400))
        self.assertEqual(checked["encounter"]["frames"], 1)
        self.assertEqual(route.combat(frames, events, self.header, (3, 1)), result)
        for bad in (events[:3], events[:2] * 2, events[::-1], events[:3] + [dict(events[3], tick=4)]):
            with self.assertRaises(ValueError):
                route.combat(frames, bad, self.header)
        for bad in (frames[:5], frames[:3] + [sample(4, 2, "paused")] + frames[4:]):
            with self.assertRaises(ValueError):
                route.combat(bad, events, self.header)

    def test_missing_and_wrong_level(self):
        with self.assertRaises(ValueError):
            route.windows(self.frames, self.events[:-1], self.header)
        self.events[-1]["detail"] = "level=4"
        with self.assertRaises(ValueError):
            route.windows(self.frames, self.events, self.header)


if __name__ == "__main__":
    unittest.main()
