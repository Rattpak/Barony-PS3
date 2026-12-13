"""Synthetic HUD diagnostics. Run with python test_hud.py."""

import unittest
import hud


def sample(x, y):
    if 21 <= x < 43 and 643 <= y < 653:
        return 255, 255, 255
    if 450 <= x < 458 and 686 <= y < 694:
        return 255, 255, 255
    if (430 <= x < 454 and 665 <= y < 683) or (366 <= x < 390 and 641 <= y < 665):
        return 195, 63, 14
    return 20, 30, 30


class TestHUD(unittest.TestCase):
    def test_pixel_centers(self):
        class Native:
            width, height = size = (1920, 1080)
            mode = "RGBA"

            def load(self):
                return self

            def __getitem__(self, point):
                return (*point, 1, 255)

        pixel = hud.logical(Native())
        self.assertEqual(pixel(0, 0), (0, 0, 1))
        self.assertEqual(pixel(1, 1), (2, 2, 1))
        self.assertEqual(pixel(1279, 719), (1919, 1079, 1))

    def test_masked_icons(self):
        result = hud.compare(sample, sample)
        self.assertFalse(result["review"])
        self.assertEqual(result["slots"][0]["stack_ink"]["host"], 64)
        blank = lambda x, y: (0, 0, 0)
        self.assertEqual(hud.compare(sample, blank)["review"], [
            "missing hp label", "slot 1 lost icon coverage", "slot 1 stack changed",
            "held 1 lost icon coverage"])

    def test_stack_only(self):
        def lost(x, y):
            return (15, 15, 15) if y >= 686 else sample(x, y)

        self.assertEqual(hud.compare(sample, lost)["review"], ["slot 1 stack changed"])

    def test_split_panel(self):
        def grid(x, y):
            if 9 <= x <= 28 and 414 <= y <= 444:
                return 213, 80, 8
            return 0, 0, 0

        result = hud.compare(grid, lambda x, y: grid(x+2, y), inventory=True,
                             split=True, bottom=True)
        self.assertFalse(result["review"])
        self.assertEqual(result["panel_offset"], -2)
        self.assertEqual(result["slots"][1]["retained"], 1)


if __name__ == "__main__":
    unittest.main()
