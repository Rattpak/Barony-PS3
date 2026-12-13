"""Exercise both sides of the death/cold-read timing boundary."""
import base64
import json
from pathlib import Path
import tempfile
import unittest

import death
from summary import FRAME


class DeathTiming(unittest.TestCase):
    def trace(self, wait, capture=0):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            meta = dict(run=folder.name, build="test", seed=42, configuration="Debug",
                        nativeOrigin=folder.name, scenario="nativedeath")
            (folder / "build.json").write_text(json.dumps(meta))
            tag = f"BNY_METRICS 1 {folder.name} "
            lines = [tag + "start test nativedeath 42 0 1920 1080 900 800 500 50 test",
                     f"BNY_WAIT frame={wait} tick={wait} write=1"]
            for frame in range(1, 9):
                us = {3: 24000, 8: 3000000}.get(frame, 20000)
                raw = FRAME.pack(7 if frame == capture else 2, us, 0, frame, 1, 2, 3,
                                 4, 0, 20, 22, 23, 800)
                lines.append(tag + f"frames {frame} " + base64.urlsafe_b64encode(raw).decode())
            lines.append(tag + "end 8 0")
            for n, stage in [(1, "hit"), (3, "death"), (6, "gameover"), (7, "settled")]:
                lines.append("BNY " + json.dumps(dict(meta, stage="survival_" + stage, tick=n,
                                                     detail=f"fr={n}", result="PASS")))
            (folder / "tty.log").write_text("\n".join(lines))
            return death.measure(folder)

    def test_followup_read(self):
        result = self.trace(7, 8)
        self.assertEqual(result["first_frame_ms"], 24)
        self.assertEqual(result["camera_frames"], 3)
        self.assertEqual(result["camera_ms"]["max"], 20)

    def test_overlay_or_capture(self):
        for frame in (1, 2, 3, 6):
            with self.assertRaisesRegex(ValueError, "profile overlay"):
                self.trace(frame)
        with self.assertRaisesRegex(ValueError, "camera interrupted"):
            self.trace(7, 3)


if __name__ == "__main__":
    unittest.main()
