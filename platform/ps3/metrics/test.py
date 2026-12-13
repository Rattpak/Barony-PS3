import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

import summary
import draws
import engine

ROOT = Path(sys.argv.pop(1))
RUN = ROOT / "test"
IDENTITY = dict(run="test", build="debug", scenario="game", seed=42, configuration="Debug")


class Metrics(unittest.TestCase):
    def setUp(self):
        (RUN / "build.json").write_text(json.dumps(IDENTITY), encoding="utf-8")
        self.lines = (RUN / "tty.log").read_text(encoding="ascii").splitlines()

    def test_report(self):
        report = summary.summary(RUN)
        self.assertTrue(report["complete"])
        self.assertEqual(report["recorded"], 11)
        active = report["active_gameplay"]
        self.assertEqual(active["frames"], 5)
        self.assertEqual(active["frame_ms"], dict(mean=48, p50=40, p95=92, p99=98.4, max=100))
        self.assertEqual(active["stalls_50ms"], 2)
        self.assertEqual(active["stalls_100ms"], 1)
        self.assertEqual(active["over_30fps_budget"], 3)
        self.assertEqual(active["outside_gpu_wait"], dict(
            valid_frames=5, p50_ms=30, p95_ms=69, within_70hz=0, within_60hz=2))
        self.assertEqual(active["worst"][0]["frame"], 6)
        self.assertEqual(active["ticks_per_second"], 50)
        self.assertEqual(active["tick_resets"], 0)
        self.assertEqual(active["totals"], dict(draws=50, triangles=100, uploads=5,
                                               waits=5, wait_us=60000, failures=0))
        self.assertEqual(active["memory_bytes"]["xdr_missing_samples"], 1)
        self.assertEqual(active["memory_bytes"]["xdr_peak_used"], 20006144)
        self.assertEqual(active["memory_bytes"]["rsx_peak_payload"], 26014336)
        self.assertEqual(report["phases"]["capture"]["seconds"], 4300)
        self.assertEqual(report["phases"]["paused"]["tick_resets"], 1)
        self.assertEqual(report["phases"]["loading"]["totals"]["draws"], 4)
        self.assertEqual([p["seconds"] for p in report["loading_intervals"]], [2,.02])
        self.assertEqual(report["phases"]["quiet"]["frame_ms"]["p50"], 30)
        self.assertEqual(report["texture_high_water_bytes"], 23552)

    def test_integrity(self):
        self.assertRaises(ValueError, summary.decode, self.lines, dict(IDENTITY,run="stale"))
        self.assertRaises(ValueError, summary.decode, self.lines, dict(IDENTITY,seed=43))
        self.assertRaises(ValueError, summary.decode, self.lines, dict(IDENTITY,build="old"))
        self.assertRaises(ValueError, summary.decode, self.lines[1:], IDENTITY)
        self.assertRaises(ValueError, summary.decode, self.lines[:-1], IDENTITY)
        self.assertRaises(ValueError, summary.decode, self.lines[:1]+self.lines[2:], IDENTITY)
        self.assertRaises(ValueError, summary.decode, self.lines[:2]+self.lines[1:], IDENTITY)
        self.assertRaises(ValueError, summary.decode, self.lines+self.lines, IDENTITY)
        self.assertRaises(ValueError, summary.decode, [self.lines[0],self.lines[1][:-1]], IDENTITY, True)
        self.assertIsNone(summary.decode(self.lines[:-1],IDENTITY,True)[2])

    def test_bound(self):
        capped = (ROOT / "capped.log").read_text(encoding="ascii").splitlines()
        self.assertRaises(ValueError,summary.decode,capped,IDENTITY)
        _, rows, dropped = summary.decode(capped,IDENTITY,True)
        self.assertEqual((len(rows),dropped),(6,5))
        with patch.object(summary, "LIMIT", 6):
            self.assertRaises(ValueError, summary.decode, self.lines, IDENTITY)
            soak = [line.replace("debug game ", "debug soak ") for line in self.lines]
            _, rows, dropped = summary.decode(soak, dict(IDENTITY, scenario="soak"))
            self.assertEqual((len(rows),dropped),(11,0))
            with patch.object(summary, "SOAK_LIMIT", 10):
                self.assertRaises(ValueError, summary.decode, soak, dict(IDENTITY, scenario="soak"))

    def test_draw_samples(self):
        _, frames, _ = summary.decode(self.lines, IDENTITY)
        prefix = (f"BNY_DRAW f=1 t={frames[0].tick} menu=0 w=2,42,1500 v=4,132,1100 "
                  "s=0,0,0 ui=0,0,0 pick=0,0,0 model=1,60 light=800,790,710 peak=1140 factor=1000")
        current = prefix + " cache=3,1,192,576,0"
        phase = frames[0].phase
        old = draws.match([prefix], frames)[phase]
        self.assertNotIn("cache", old)
        new = draws.match([current], frames)[phase]
        self.assertEqual(new["cache"]["hit_fraction"], .75)
        self.assertEqual(new["passes"]["world"]["median_ms"], 1.5)
        self.assertEqual(new["light"]["peak"], 1.14)
        queue = draws.match([current+" fifo=5,2,1234"], frames)[phase]
        self.assertEqual(queue["fifo"]["wraps"], 2)
        self.assertEqual(queue["fifo"]["wait"]["median_ms"], 1.234)
        clipped = current + " fifo=5,2,1234 culled="
        self.assertEqual(draws.match([clipped+"2,72"], frames)[phase]["culled_voxels"],
                         dict(calls=2, vertices=72))
        self.assertEqual(draws.fields(clipped+"0,0")["culled"], (0, 0))
        for invalid in ("2,6", "0,72", "1,35", "1", "1,6,7"):
            self.assertRaises(ValueError, draws.fields, clipped+invalid)
        self.assertRaises(ValueError, draws.match, [current+" fifo=4,0,2"], frames)
        self.assertRaises(ValueError, draws.match, [current, current], frames)
        self.assertRaises(ValueError, draws.match, [prefix+" cache=4,1,0,0,0"], frames)
        self.assertRaises(ValueError, draws.match, [current.replace("f=1 ", "f=9999 ")], frames)
        self.assertRaises(ValueError, draws.match, [current+" menu=1"], frames)
        self.assertRaises(ValueError, draws.match, [current.replace("t=", "t=999",1)], frames)

    def test_engine(self):
        _, frames, _ = summary.decode(self.lines, IDENTITY)
        line = (f"BNY_LOOP f=1 t={frames[0].tick} menu=0 total=1000 ticks=2,0 "
                "outer=10,190,10,490 logic=90,10,10,10,10,10,10,10 "
                "camera=1,60,10,10,10,10 hud=100,40,10,50,200 swap=20,150,10,70,50")
        output = engine.match([line], frames)["loading"]
        self.assertEqual(output["ticks"], 2)
        self.assertEqual(output["median_ms"]["events_other"], .1)
        self.assertEqual(output["median_ms"]["body_other"], .03)
        self.assertEqual(output["median_ms"]["present"], .15)
        self.assertNotIn("ui", output)
        self.assertEqual(output["steady_tick"]["median_ms"]["entities"], .005)
        ui = line + " ui=123,2,1,40,36,0,2,77"
        stats = engine.match([ui], frames)["loading"]["ui"]
        self.assertEqual(stats["images"]["hit_fraction"], 123/125)
        self.assertEqual(stats["text"]["totals"]["build_us"], 77)
        self.assertEqual(stats["text"]["worst"][0]["frame"], 1)
        self.assertRaises(ValueError, engine.match, [ui + ",0"], frames)
        self.assertRaises(ValueError, engine.match, [ui.replace(",2,77", ",0,77")], frames)
        self.assertRaises(ValueError, engine.match, [ui, line], frames)
        dropped = engine.match([ui.replace("ticks=2,0", "ticks=2,3")], frames)["loading"]
        self.assertNotIn("steady_tick", dropped)
        self.assertRaises(ValueError, engine.match, [line,line], frames)
        self.assertRaises(ValueError, engine.match, [line.replace("total=1000","total=980")], frames)
        self.assertRaises(ValueError, engine.match, [line.replace("logic=90","logic=200")], frames)
        self.assertRaises(ValueError, engine.match, [line.replace("f=1","f=9")], frames)


if __name__ == "__main__":
    unittest.main()
