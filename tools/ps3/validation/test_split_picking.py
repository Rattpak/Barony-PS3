"""Run pair checks without the game or hardware."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from host.test import check_split_picks


class Split(unittest.TestCase):
    def setUp(self):
        self.floor = dict(camera0=[0, 0, 1920, 540], camera1=[0, 540, 1920, 540])
        self.picks = [dict(milestone=f"p{i+1}_pick", directed=1, assigned=1, paused=0,
                           player=i, target=269-i, pixel=1000+i, resolved=269-i,
                           px=960, py=270+540*i, us=8001) for i in (0, 1)]

    def test_pair(self):
        check_split_picks(self.picks, self.floor)

    def test_wrong_second_view(self):
        for key, bad in dict(player=0, directed=0, assigned=0, paused=1, py=270, px=961,
                             resolved=269, pixel=1000, us=-1).items():
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                check_split_picks([self.picks[0], dict(self.picks[1], **{key: bad})], self.floor)

    def test_order(self):
        for sequence in ([], self.picks[1:], self.picks*2, self.picks[::-1]):
            with self.assertRaises(RuntimeError):
                check_split_picks(sequence, self.floor)


if __name__ == "__main__":
    unittest.main()
