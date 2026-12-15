"""Check sampled renderer timings against the replay frame offsets."""
import unittest

from labyrinth import render_samples, render_window


def line(frame, entities):
    return (f"BNY_RENDER f={frame} entities={entities} vox=9,25 sprites=3,8 "
            "matrix=5 light=7 submit=15 cull=1 world=23 quads=6,9")


class RenderWindowTest(unittest.TestCase):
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

    def test_invalid_samples(self):
        for lines in ([line(0, 1)], [line(30, 1), line(30, 2)], [line(30, 10)[:-2]]):
            with self.assertRaises(ValueError):
                render_samples(lines)


if __name__ == "__main__":
    unittest.main()
