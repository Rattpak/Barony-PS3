"""Synthetic physical-report regressions. These do not establish console input."""
from pathlib import Path
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_pad import FIELDS, verify


def route():
    def frame(n, **fields):
        record = dict.fromkeys(FIELDS, 0)
        record.update(f=n, port=1, gen=1, pads=1, play=1, hp=30)
        record.update(fields)
        return record
    return [frame(1, menu=1, play=0), frame(2, controls=1), frame(3, x16=64),
            frame(4, inv=1), frame(5, pause=1), frame(6),
            frame(7, port=0, gen=0, pads=0, pause=1),
            frame(8, gen=2, controls=1), frame(9, gen=2, x16=128)]


class TestPad(unittest.TestCase):
    def test_reclaim(self):
        r = verify(route())[0]
        self.assertTrue(all(r[k] for k in r if k != "shop"))
        self.assertFalse(r["shop"])

    def test_unassigned(self):
        rows = route()
        rows[6]["pads"] = 1
        self.assertFalse(verify(rows)[0]["disconnected"])

    def test_same_device_instance(self):
        rows = route()
        rows[7]["gen"] = rows[8]["gen"] = 1
        self.assertFalse(verify(rows)[0]["reclaimed"])

    def test_menu_input_and_floor_warp(self):
        rows = route()
        rows[1]["controls"] = 0
        rows[8]["level"] = 1
        self.assertFalse(verify(rows)[0]["moved"])

    def test_wrong_port_or_duplicate_assignment(self):
        rows = route()
        rows[0]["port"] = 2
        with self.assertRaises(ValueError):
            verify(rows)
        rows = route()
        rows.append(dict(rows[-1],seat=1))
        with self.assertRaises(ValueError):
            verify(rows)

    def test_two_separate_seats(self):
        rows = route()
        rows[-1]["pads"] = 3
        rows.append(dict(rows[-1],seat=1,port=2))
        result = verify(rows)
        self.assertTrue(result[1]["gameplay"])
        self.assertFalse(result[1]["moved"])


if __name__ == "__main__":
    unittest.main()
