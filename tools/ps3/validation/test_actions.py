"""Check the compact action trace parser using in-memory synthetic fields."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_game
from host.test import BASE_FLOORS, ACTION_FLOORS


def fixture(seed):
    floors = [BASE_FLOORS[seed]] + ACTION_FLOORS[seed]
    loaded = dict(milestone="reload", seed=seed, map_seed=floors[0][0], tiles_fnv1a=floors[0][1])
    rows = []
    level = 1
    for uid, (name, before, after) in enumerate([
            ("item", 12, 13), ("door", 0, 2), ("ladder", 1, 2),
            ("ladder", 2, 3), ("npc", 0, 1)], start=1):
        pixel = 77 if name == "npc" else uid  # Child limb of the shopkeeper.
        at = level
        for prefix in ("uid_", "action_"):
            effect = prefix == "action_"
            if name == "ladder" and effect:
                level += 1
            map_seed, tiles = floors[level - 1]
            values = dict(synthetic=1, assigned=1, paused=0, key=seed, mapseed=map_seed,
                          tiles=tiles, target=uid, pixel=pixel, resolved=uid, tooltip=uid,
                          level=level, at=at, before=before, after=after if effect else -1)
            rows.append(dict(stage=prefix + name, detail=" ".join(f"{k}={v}" for k, v in values.items())))
    return rows, loaded


class ActionTraceTests(unittest.TestCase):
    def test_complete_route(self):
        for seed in BASE_FLOORS:
            rows, loaded = fixture(seed)
            self.assertEqual([r["stage"] for r in rows], check_game.stages("actions")[5:-1])
            check_game.verify_actions(rows, loaded)

    def test_missing_ladder(self):
        rows, loaded = fixture(371970)
        with self.assertRaises(RuntimeError):
            check_game.verify_actions(rows[:6] + rows[8:], loaded)

    def test_bad_selection_or_effect(self):
        for index, field, value in [(0, "pixel", 44), (0, "tooltip", 88), (1, "after", 12),
                                    (2, "assigned", 0), (3, "paused", 1), (5, "after", 3),
                                    (7, "tiles", 0), (8, "resolved", 77)]:
            rows, loaded = fixture(123456)
            rows[index]["detail"] += f" {field}={value}"
            with self.subTest(index=index, field=field), self.assertRaises((ValueError, RuntimeError)):
                check_game.verify_actions(rows, loaded)

    def test_wrong_floor_even_when_consistent(self):
        rows, loaded = fixture(371970)
        for row in rows[7:]:
            row["detail"] += " tiles=12345"
        with self.assertRaisesRegex(RuntimeError, "wrong ladder destinations"):
            check_game.verify_actions(rows, loaded)


if __name__ == "__main__":
    unittest.main()
