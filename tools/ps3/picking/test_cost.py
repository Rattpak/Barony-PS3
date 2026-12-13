import json
import unittest

import cost


def event(meta, stage, detail="", tick=20):
    return "BNY " + json.dumps(dict(meta, tick=tick, stage=stage, result="PASS", detail=detail))


def sample(n, uid, y):
    return (f"BNY_PICK n={n} t=20 view=0,{y},1280,360 at=640,{y+180} uid={uid} "
            f"error=0 us={100*n} calls=5 vertices=40 rejected=12")


class PickingCost(unittest.TestCase):
    def setUp(self):
        self.meta = dict(run="synthetic", build="fixture", configuration="Debug", scenario="split", seed=1)
        self.lines = [
            event(self.meta, "floor", "cam0=0,0,1280,360 cam1=0,360,1280,360"),
            sample(1, 301, 0),
            event(self.meta, "progress",
                  "event=p1_pick directed=1 player=0 target=259 pixel=301 resolved=259 px=640 py=180"),
            sample(2, 258, 360),
            event(self.meta, "progress",
                  "event=p2_pick directed=1 player=1 target=258 pixel=258 resolved=258 px=640 py=540"),
            event(self.meta, "shutdown"),
        ]

    def test_split(self):
        result = cost.match(self.lines, self.meta)
        stats = result["sampled_cpu_queries"]
        self.assertEqual(stats["p50_us"], 150)
        self.assertEqual(stats["p95_us"], 195)
        self.assertEqual(stats["rejected"], 24)
        self.assertEqual(result["directed"][0]["target"], 259)
        self.assertEqual(result["directed"][0]["uid"], 301)

    def test_mismatch(self):
        for index, old, new in [(1, "n=1", "n=2"), (2, "pixel=301", "pixel=300"),
                                (3, "at=640", "at=641"), (4, "directed=1", "directed=0"),
                                (3, "t=20", "t=19"), (3, "error=0", "error=2"),
                                (3, "rejected=12", "rejected=41"), (5, "synthetic", "different")]:
            lines = self.lines[:]
            lines[index] = lines[index].replace(old, new)
            self.assertRaises(ValueError, cost.match, lines, self.meta)
        self.assertRaises(ValueError, cost.match, self.lines[:-1], self.meta)
        self.assertRaises(ValueError, cost.match, self.lines[1:], self.meta)

    def test_gpu(self):
        meta = dict(self.meta, scenario="gpu")
        lines = ["gpu split uid views=2 pixels=16384 readUs=183 waitUs=31 pass",
                 event(meta, "gpu"), event(meta, "shutdown")]
        self.assertEqual(cost.match(lines, meta)["rsx_reference"]["read_us"], 183)
        self.assertRaises(ValueError, cost.match, lines[1:], meta)

    def test_actions(self):
        meta = dict(self.meta, scenario="actions")
        lines = []
        for i, name in enumerate(cost.STAGES["actions"], 1):
            lines += [sample(i, i, 0), event(meta, name, f"target={i} resolved={i} pixel={i} tooltip={i}")]
        lines.append(event(meta, "shutdown"))
        self.assertEqual(cost.match(lines, meta)["sampled_cpu_queries"]["count"], 5)
        self.assertRaises(ValueError, cost.match, lines[2:], meta)


if __name__ == "__main__":
    unittest.main()
