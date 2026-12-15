"""Check sampled renderer timings against the replay frame offsets."""
import unittest

from labyrinth import display_windows, render_samples, render_window


def line(frame, entities):
    return (f"BNY_RENDER f={frame} entities={entities} vox=9,25 sprites=3,8 "
            "matrix=5 light=7 submit=15 cull=1 world=23 quads=6,9")


class RenderWindowTest(unittest.TestCase):
    def test_display_pacing(self):
        record = "BNY_PACING i=0 flips=60 us=1051050 cadence=58,1,1,0 backend_us=60 scanout_us=60000"
        view = dict(frames=60)
        display_windows([], [view])
        self.assertIsNone(view["display_fps"])
        display_windows([record], [view])
        self.assertEqual(view["display_fps"], 57.09)
        self.assertEqual(view["single_refresh"], 58)
        self.assertEqual(view["double_refresh"], 1)
        self.assertEqual(view["longer_refresh"], 1)
        self.assertEqual(view["backend_ms"], 0.001)
        self.assertEqual(view["scanout_ms"], 1)
        for logs in ([record, record], [record.replace("i=0", "i=1")],
                     [record.replace("58,1,1,0", "57,1,1,1")], [record.replace("60 us", "61 us")],
                     [record.replace("58,1,1,0", "60,1,1,0")], [record + " truncated"]):
            with self.assertRaises(ValueError):
                display_windows(logs, [view])

    def test_submission_deadlines(self):
        pacing = "BNY_PACING i=0 flips=60 us=1034366 cadence=58,2,0,0 backend_us=60 scanout_us=60000"
        queue = "BNY_QUEUE i=0 phase_us=60000 missed_us=18000 behind=1 unknown=0"
        view = dict(frames=60)
        display_windows([pacing], [view])
        self.assertIsNone(view["submitted_late"])
        display_windows([pacing, queue], [view])
        self.assertEqual((view["queue_phase_ms"], view["missed_phase_ms"], view["submitted_late"]),
                         (1.0, 9.0, 1))
        for logs in ([queue], [pacing, queue, queue], [pacing, queue.replace("i=0", "i=1")],
                     [pacing, queue.replace("unknown=0", "unknown=1")],
                     [pacing, queue.replace("18000", "1000")], [pacing, queue+"!"]):
            with self.assertRaises(ValueError):
                display_windows(logs, [view])

    def test_offset_and_inclusive_timers(self):
        samples = render_samples(["BNY_LOOP f=31", line(30, 100), line(60, 40),
                                  line(90, 45), line(120, 100)])
        view = render_window(samples, 30, 90)
        self.assertEqual(view["render_samples"], 2)
        self.assertEqual(view["median_entities_us"], 42.5)
        self.assertEqual(view["median_voxel_calls"], 9)
        self.assertEqual(view["median_voxel_us"], 25)
        self.assertEqual(view["median_quad_batches"], 6)
        self.assertEqual(view["median_quad_upload_us"], 9)

    def test_absent_samples(self):
        view = render_window({}, 10, 70)
        self.assertEqual(view["render_samples"], 0)
        self.assertIsNone(view["median_entities_us"])
        self.assertIsNone(view["median_block_us"])

    def test_voxel_subtimings(self):
        cost = "BNY_MODELCOST f=60 faces=3 blocks=2 emit=4 calls=5"
        rows = render_samples([line(30, 50), line(60, 90), cost])
        view = render_window(rows, 0, 60)
        self.assertEqual(view["model_samples"], 1)
        self.assertEqual(view["median_mesh_us"], 4)
        self.assertEqual(view["median_block_us"], 2)
        self.assertEqual(view["median_face_us"], 3)
        self.assertEqual(view["median_mesh_calls"], 5)
        for lines in ([cost], [line(60, 90), cost, cost], [line(60, 90), cost[:-1]]):
            with self.assertRaises(ValueError):
                render_samples(lines)

    def test_invalid_samples(self):
        for lines in ([line(0, 1)], [line(30, 1), line(30, 2)], [line(30, 10)[:-2]]):
            with self.assertRaises(ValueError):
                render_samples(lines)


if __name__ == "__main__":
    unittest.main()
