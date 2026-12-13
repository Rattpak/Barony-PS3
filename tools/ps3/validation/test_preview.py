"""Pure preview checks. Do not require a build, content or archived runs."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host"))
from preview import survey, verify_known
from test import ACTION_FLOORS, BASE_FLOORS


class OfflineSurveyTests(unittest.TestCase):
    def test_order_and_limits(self):
        for seeds, levels in [([1], [1, 1]), ([1], [2, 1]), ([], [1]), ([1], [5]),
                              ([1], [24]), ([1, 1], [1]), ([0], [1]), ([2**31], [1]),
                              (list(range(1, 3000)), [1, 2])]:
            with self.assertRaises(ValueError):
                survey(seeds, levels, 1)

    def test_fingerprint_requires_ordinary_prefix(self):
        key = 123456
        baseline = [BASE_FLOORS[key]] + ACTION_FLOORS[key]
        rows = [dict(level=i+1, map_seed=v[0], preparation_tiles=v[1]) for i, v in enumerate(baseline)]
        self.assertEqual(verify_known({key: rows}), 3)
        self.assertEqual(verify_known({key: rows[1:]}), 0)
        self.assertEqual(verify_known({key: [rows[0], rows[2]]}), 1)
        self.assertEqual(verify_known({42: rows}), 0)
        for field in ("map_seed", "preparation_tiles"):
            rows[1][field] += 1
            with self.assertRaisesRegex(RuntimeError, "123456/2"):
                verify_known({key: rows})
            rows[1][field] -= 1


if __name__ == "__main__":
    unittest.main()
