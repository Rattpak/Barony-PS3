"""Run with python -B tools/ps3/validation/test_labyrinth_pixels.py."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

from labyrinth_pixels import compare, read_pixels


RGB = b"\n #\x00\x01\x02\x03\x04\x05\x06\x07\xff"
P6 = b"P6\n2 2\n255\n"


def run_fixture(folder, tick):
    folder.mkdir()
    (folder / "labyrinth.ppm").write_bytes(P6 + RGB)
    (folder / "labyrinth-probe.txt").write_text("fixed 25.15 15.10 188 10.5 1")
    head = dict(run=folder.name, build=folder.name + "-Debug", scenario="walk")
    events = [dict(head, stage=stage, result="PASS", tick=t, detail=detail)
              for stage, t, detail in (
                  ("probe_reload", 26, "key=1 mapseed=2 level=11 w=48 h=48 tiles=3 "
                                        "hp=109 class=2 inv=38 weapon=166"),
                  ("progress", 405, "event=view i=0 x=25.15 y=15.10 z=-1.00 yaw=188.00 pitch=10.50"),
                  ("capture", tick, "labyrinth"))]
    data = dict(head, environment="DEX", status="PASS", errors=[], events=events)
    (folder / "assessment.json").write_text(json.dumps(data), encoding="utf-8-sig")


class LabyrinthPixels(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.base, self.test = self.folder / "base.ppm", self.folder / "test.ppm"
        self.base.write_bytes(P6 + RGB)

    def test_unchanged(self):
        self.test.write_bytes(P6 + RGB)
        self.assertEqual(read_pixels(self.base), ((2, 2), RGB))
        self.assertTrue(compare(self.base, self.test)["passed"])

    def test_one_channel_one_bit_last_pixel(self):
        self.test.write_bytes(P6 + RGB[:-1] + b"\xfe")
        report = compare(self.base, self.test)
        self.assertFalse(report["passed"])
        self.assertEqual(report["changed_pixels"], 1)
        self.assertEqual(report["changed_channels"], 1)
        self.assertEqual(report["first_difference"]["candidate"], (6, 7, 254))
        self.assertEqual(report["bounds_inclusive_xyxy"], [1, 1, 1, 1])

    def test_same_bytes_different_dimensions(self):
        self.test.write_bytes(b"P6\n4 1\n255\n" + RGB)
        self.assertFalse(compare(self.base, self.test)["passed"])

    def test_bad_format_or_length(self):
        for data in (P6 + RGB[:-1], P6 + RGB + b"\n", b"P6\n2 2\n65535\n" + RGB, b"\xff\xd8"):
            self.test.write_bytes(data)
            with self.assertRaises(ValueError):
                compare(self.base, self.test)

    @unittest.skipUnless(importlib.util.find_spec("PIL"), "Pillow optional")
    def test_png_lossless_only(self):
        from PIL import Image
        image = Image.frombytes("RGB", (2, 2), RGB)
        image.save(self.test, format="PNG")
        self.assertTrue(compare(self.base, self.test)["passed"])
        image.convert("RGBA").save(self.test, format="PNG")
        with self.assertRaises(ValueError):
            compare(self.base, self.test)

    def test_run_metadata(self):
        a, b, c = (self.folder / name for name in ("reference", "candidate", "late"))
        run_fixture(a, 406)
        run_fixture(b, 406)
        run_fixture(c, 407)
        self.assertTrue(compare(a, b)["passed"])
        report = compare(a, c)
        self.assertFalse(report["passed"])
        self.assertTrue(report["pixels_identical"])
        self.assertEqual(report["context_mismatches"], {"capture_tick": [406, 407]})
        (b / "labyrinth-probe.txt").write_text("route -1 -1 0 0 0")
        with self.assertRaises(ValueError):
            compare(a, b)


if __name__ == "__main__":
    unittest.main()
