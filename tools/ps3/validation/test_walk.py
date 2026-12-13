"""Exercise navigation trace checks without launching the game or saving logs."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_game
from host.test import (ACTION_FLOORS, BASE_FLOORS, check_action_route, check_walk, map_seeds,
                       itinerary, exit_label, check_expedition, resume_arrival, check_pack, PACK_STAGES,
                       check_boss, check_battle, BOSS_STAGES)


def fixture(seed):
    floors = [BASE_FLOORS[seed]] + ACTION_FLOORS[seed]
    loaded = dict(milestone="reload", level=1, seed=seed, map_seed=floors[0][0], tiles_fnv1a=floors[0][1])
    state = dict(synthetic=1, assigned=1, key=seed, paused=0, hp=40, doors=0,
                 down=0, uid=0, tip=0, samples=0, dist=0, turn=0, step=0, plans=0)
    rows = []

    def emit(name, level, **changes):
        state.update(changes, level=level, mapseed=floors[level-1][0], tiles=floors[level-1][1])
        detail = " ".join(f"{k}={v}" for k, v in state.items())
        if name in ("walk_door", "walk_open"):
            detail += f" event={name}"
            name = "progress"
        rows.append(dict(stage=name, detail=detail))

    for index in (1, 2):
        state["from"] = index
        emit("walk_start", index, uid=0, tip=0)
        emit("walk_door", index, uid=20+index, tip=20+index, plans=index)
        emit("walk_open", index, doors=index)
        emit("walk_ladder", index, uid=40+index, tip=40+index, samples=index*100,
             dist=index*1000, turn=index*300, step=350)
        emit("walk_floor", index+1, down=index)
    return rows, loaded


class NavigationTraceTests(unittest.TestCase):
    def test_walk(self):
        for seed in BASE_FLOORS:
            rows, loaded = fixture(seed)
            check_game.verify_walk(rows, loaded)

    def test_fresh_start(self):
        seed = 371970
        floors = [(0, 3999251325), BASE_FLOORS[seed]] + ACTION_FLOORS[seed]
        events = []
        state = dict(seed=seed, game_key=seed, hp=40, paused=0, doors=0, target_uid=0, tooltip_uid=0,
                     distance=0, turns=0, samples=0, largest_step=1, replans=0)

        def emit(name, level, **changes):
            state.update(changes, level=level, descents=level,
                         map_seed=floors[level][0], tiles_fnv1a=floors[level][1])
            events.append(dict(state, milestone=name))

        emit("start_map", 0)
        for level in range(3):
            emit("walk_start", level, origin=level)
            if not level:
                emit("walk_switch", level, target_uid=10, tooltip_uid=10)
                emit("walk_powered", level)
            emit("walk_ladder", level, target_uid=100+level, tooltip_uid=100+level,
                 distance=25*(level+1), turns=level+1, samples=20*(level+1), replans=level+1)
            emit("walk_floor", level+1)
        check_walk(events, 3, 0)
        check_action_route(events, seed, 3, 0)
        with self.assertRaisesRegex(RuntimeError, "switch"):
            check_walk(events[:2] + events[4:], 3, 0)
        with self.assertRaisesRegex(RuntimeError, "start-map fingerprint"):
            events[0]["tiles_fnv1a"] = 1
            check_action_route(events, seed, 3, 0)

    def test_secret_exits_and_index_reuse(self):
        self.assertEqual(itinerary(2, 3, 2), [(2, False), (3, True), (3, False)])
        self.assertEqual(itinerary(5, 7, 5), [(5, False), (6, True), (7, True), (7, False)])
        self.assertEqual(itinerary(18, 24, 18),
                         [(18, False), (19, True), (20, True), (21, False), (22, False),
                          (23, False), (24, False)])
        self.assertEqual(exit_label(18, False, 18), "walk_portal")
        self.assertEqual(exit_label(19, True, 18), "walk_ladder")
        self.assertEqual(exit_label(20, True, 18), "walk_portal")
        for args in ((1, 24, 0), (6, 8, 5), (2, 3, 3), (0, 6, 5), (0, 20, 18), (0, 21, 8)):
            with self.subTest(args=args), self.assertRaises(ValueError):
                itinerary(*args)

    def test_secret_seed_stream(self):
        seed = 123456
        events = [dict(milestone="walk_floor", map_seed=map_seeds(seed, 103)[103], tiles_fnv1a=3852967263),
                  dict(milestone="walk_floor", map_seed=ACTION_FLOORS[seed][1][0],
                       tiles_fnv1a=ACTION_FLOORS[seed][1][1])]
        check_action_route(events, seed, 3, 2, 2)
        events[0]["map_seed"] = events[-1]["map_seed"]
        with self.assertRaisesRegex(RuntimeError, "wrong secret destination"):
            check_action_route(events, seed, 3, 2, 2)

    def test_continuation_rejects_paths(self):
        for bad in ("../other", "f"*33, "F"*32, "not a run"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                resume_arrival(bad, 123456, 16, "")

    def test_cleric_resources(self):
        start = dict(milestone="walk_start", mana=30, hunger=1000, secret=0,
                     hotbar_inputs=0, potions=0, casts=0, experience_level=1)
        start["class"] = 5
        end = dict(start, milestone="walk_floor", mana=5, hotbar_inputs=50, potions=1, casts=1)
        check_expedition([start, end], "cleric")
        for bad in (dict(mana=-1), dict(hunger=0), dict(potions=3), dict(hotbar_inputs=0)):
            with self.subTest(bad=bad), self.assertRaises(RuntimeError):
                check_expedition([start, dict(end, **bad)], "cleric")
        with self.assertRaisesRegex(RuntimeError, "decreased"):
            check_expedition([end, start], "cleric")

    def test_wizard_projectile_count(self):
        row = {"class": 7, "milestone": "walk_floor", "mana": 36, "hunger": 999,
               "experience_level": 1, "hotbar_inputs": 29, "potions": 0, "secret": 0,
               "spell_reports": 4, "casts": 2, "last_projectile": 735}
        check_expedition([row], "wizard")
        for bad in [dict(casts=14), dict(last_projectile=0), dict(casts=0)]:
            with self.assertRaisesRegex(RuntimeError, "projectile"):
                check_expedition([dict(row, **bad)], "wizard")

    def test_inventory_path(self):
        rows = [dict(milestone=name, food_uid=178, food_count=int(i < 5), shield_uid=166,
                     shield_on=int(i != 1), level=5, map_seed=123, hp=30, assigned=1, paused=0,
                     inventory_open=int(3 <= i <= 5), hunger=874 if i < 5 else 1274,
                     pack_inputs=i+1, pack_moves=int(i >= 4)) for i, name in enumerate(PACK_STAGES)]
        for row in rows:
            row["class"] = 5
        check_pack(rows)
        for i, key, value in ((1, "shield_on", 1), (2, "shield_uid", 0), (3, "assigned", 0),
                              (4, "pack_moves", 0), (4, "food_uid", 170), (5, "food_count", 1),
                              (5, "hunger", 871), (6, "inventory_open", 1)):
            invalid = rows.copy()
            invalid[i] = dict(rows[i], **{key: value})
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                check_pack(invalid)

    def test_citadel_scrolls(self):
        def arrivals(*floors):
            return [{"level": level, "sc": sum(level > f for f in floors)}
                    for level in range(1, 21)]

        check_game.check_citadel.summons(613018, arrivals(16, 17, 18))
        for second in range(6, 17):
            check_game.check_citadel.summons(613009, arrivals(1, second, max(16, second + 1)))
        for seed, sequence in ((123456, (1, 16, 17)), (613018, (1, 16, 17)),
                               (613009, (16, 17, 18)), (613009, (1, 5, 16)),
                               (613009, (1, 6, 6)), (613009, (1, 16)), (613009, (1, 17, 18))):
            with self.subTest(seed=seed, sequence=sequence), self.assertRaises(ValueError):
                check_game.check_citadel.summons(seed, arrivals(*sequence))

    def test_battle_credit(self):
        start = dict(milestone="walk_start", battle_inputs=0, battle_hits=0, battle_guard_inputs=0)
        guard = dict(milestone="battle_guard", against=152, hp=30, paused=0, assigned=1,
                     defending_now=1, battle_guard_inputs=6)
        kill = dict(milestone="battle_defeat", against=152, hp=26, paused=0, assigned=1, old_kills=0,
                    kills=1, old_level=1, old_xp=96, xp=13, experience_level=2, tick=504,
                    release_tick=502, enemy_hp_before=10, enemy_hp_after=0, battle_inputs=1)
        end = dict(milestone="walk_floor", battle_inputs=1, battle_hits=0, battle_guard_inputs=6)
        rows = [start, guard, kill, end]
        check_battle(rows)
        check_battle([start, guard, dict(kill, old_xp=5, experience_level=1), end])
        for i, key, value in ((1, "against", 0), (1, "defending_now", 0), (2, "battle_inputs", 0),
                              (2, "kills", 0), (2, "enemy_hp_after", 1), (2, "release_tick", 490),
                              (2, "old_level", 2), (2, "hp", 0), (2, "paused", 1)):
            invalid = rows.copy()
            invalid[i] = dict(rows[i], **{key: value})
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                check_battle(invalid)

    def test_herx_proof(self):
        self.assertEqual(itinerary(20, 25), [(20, False), (25, False)])
        self.assertEqual(exit_label(20, False, 0), "walk_portal")
        rows = [dict(milestone=k, level=20, hp=31, boss_uid=120, boss_initial=1250,
                     boss_hp=h, boss_inputs=i) for i, (k, h) in
                enumerate(zip(BOSS_STAGES, (1250, 1240, 0, 0)))]
        rows.insert(3, dict(milestone="walk_portal", level=20))
        rows.append(dict(milestone="walk_floor", level=25))
        check_boss(rows)
        for bad in (rows[:-1], rows[:3]+rows[4:], rows[:2]+[rows[3], rows[2]]+rows[4:]):
            with self.assertRaisesRegex(RuntimeError, "portal"):
                check_boss(bad)
        for i, key, value in ((1, "boss_hp", 1250), (1, "boss_uid", 1), (2, "boss_hp", 5),
                              (2, "boss_inputs", 0), (4, "boss_initial", 0), (5, "level", 24)):
            invalid = rows.copy()
            invalid[i] = dict(rows[i], **{key: value})
            with self.subTest(key=key), self.assertRaises(RuntimeError):
                check_boss(invalid)

    def test_map_sequence(self):
        self.assertEqual(map_seeds(371970, 6)[1:],
                         [784521445, 227469843, 845287730, 525107529, 356469597, 1580988829])

    def test_missing_doors_or_floors(self):
        rows, loaded = fixture(371970)
        for bad in [rows[:1]+rows[3:], rows[:2]+rows[3:], rows[1:], rows[:-1], rows+rows]:
            with self.assertRaises(RuntimeError):
                check_game.verify_walk(bad, loaded)

    def test_wrong_input_or_state(self):
        for index, field in [(1, "tip=0"), (3, "dist=0"), (3, "turn=0"), (3, "samples=1"),
                             (4, "step=5000"), (4, "down=0"), (5, "assigned=0"),
                             (8, "paused=1"), (9, "hp=0"), (9, "tiles=99"), (9, "level=8")]:
            rows, loaded = fixture(123456)
            rows[index]["detail"] += " " + field
            with self.subTest(index=index, field=field), self.assertRaises((ValueError, RuntimeError)):
                check_game.verify_walk(rows, loaded)


if __name__ == "__main__":
    unittest.main()
