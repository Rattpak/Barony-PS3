"""Regression checks for split viewport captures using synthetic RGB values."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_split_frame


def pixels(width, height, tint=False):
    data = bytearray(b"\x19\x1b\x1f" * (width * height))
    for y0 in (0, 360):
        for y in range((y0+12)*height//720, (y0+23)*height//720):
            for x in range(750*width//1280, 780*width//1280):
                pos = (y*width+x)*3
                data[pos:pos+3] = b"\x00\xa0\x00" if tint and y0 else b"\xff\xff\xff"
    return data


class SplitCaptureTests(unittest.TestCase):
    def test_clean(self):
        for w, h in ((1280, 720), (1920, 1080)):
            result = check_split_frame.check("inventory", w, h, pixels(w, h))
            self.assertEqual(len(result["labels"]), 2)

    def test_missing_quad(self):
        w, h = 1280, 720
        data = pixels(w, h)
        for y in range(h):
            start, end = (y*w + w - y*w//h)*3, (y+1)*w*3
            data[start:end] = bytes(end-start)
        with self.assertRaisesRegex(ValueError, "black triangle"):
            check_split_frame.check("p2_inventory", w, h, data)

    def test_leaked_color(self):
        with self.assertRaisesRegex(ValueError, "player 2 XP"):
            check_split_frame.check("floor", 1920, 1080, pixels(1920, 1080, True))

    def test_invalid(self):
        with self.assertRaisesRegex(ValueError, "size"):
            check_split_frame.check("floor", 1280, 720, bytes(32))


if __name__ == "__main__":
    unittest.main()
