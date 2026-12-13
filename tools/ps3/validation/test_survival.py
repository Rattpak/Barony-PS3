"""Reject incomplete or mismatched host survival evidence, offline."""
from pathlib import Path
from contextlib import redirect_stdout
import io
import json
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_game import fields
from host.check_survival import verify, check


def sample():
    info = dict(seed=42, build="build", run="one")
    rows = []

    def event(label, **kw):
        index = len(rows)
        rows.append(dict(info, milestone=label, scenario="new", result="PASS", ms=index * 20, tick=index,
                         pad=1, assigned=1, input_count=index, **kw))

    def player(label, floor=1, **kw):
        event(label, level=floor, game_key=42, **{"class": 7}, **kw)

    for name in ["start", "first_frame", "title", "menu", "lobby", "character"]:
        event(name)
    player("start_map", 0)
    player("walk_start", 0)
    player("walk_switch", 0)
    player("walk_powered", 0)
    player("walk_ladder", 0, target_uid=19, tooltip_uid=19)
    player("walk_floor")
    player("survival_ready", slot_live=1, slot_disk=1, hp=20)
    player("survival_learn")
    player("survival_select", current_mp=50)
    player("survival_cast", cast_uid=1, spell=4, initial_mp=50, current_mp=43)
    player("survival_attack", target_uid=3, target_distance=12, before=40)
    player("survival_hit", target_uid=3, before=40, after=32, swing=1, attempts=1)
    player("survival_hurt")
    event("survival_death", player_hp=0, killer_uid=3, cause=1, hurt=13,
          slot_live=0, slot_disk=0, walked=111)
    event("survival_permadeath", slot_live=0, slot_disk=0)
    player("survival_restart", 0, player_hp=20, slot_live=1, slot_disk=1)
    rows[-1]["tick"] = 1
    event("quit_request")
    return rows, info


class SurvivalTest(unittest.TestCase):
    def test_success(self):
        self.assertEqual(verify(*sample())["damage"], 8)

    def test_invalid(self):
        for name, key, value in [
                ("character", "run", "stale"), ("walk_ladder", "tooltip_uid", 0),
                ("survival_ready", "slot_disk", 0), ("survival_cast", "cast_uid", 0),
                ("survival_cast", "current_mp", 50), ("survival_hit", "after", 40),
                ("survival_hit", "target_uid", 7), ("survival_hit", "swing", 0),
                ("survival_death", "player_hp", 1), ("survival_death", "cause", 0),
                ("survival_death", "slot_live", 1), ("survival_permadeath", "slot_disk", 1),
                ("survival_restart", "level", 1), ("survival_restart", "player_hp", 0)]:
            with self.subTest(stage=name, key=key):
                events, info = sample()
                next(event for event in events if event["milestone"] == name)[key] = value
                with self.assertRaises(RuntimeError):
                    verify(events, info)

    def test_debug_transport(self):
        events, info = sample()
        info["seed"] = 371970
        rows = []
        for event in events[1:]:
            name = event["milestone"]
            state = dict(ms=event["ms"], synthetic=1, assigned=1, paused=0)
            if "level" in event:
                level = event["level"]
                state.update(level=level, key=info["seed"], hp=20, mapseed=784521445 if level else 0,
                             tiles=3801358116 if level else 3999251325)
                state["class"] = 7
            if name.startswith("walk_"):
                moved = int(name != "walk_start")
                state.update(uid=19, tip=19, plans=moved, doors=0, samples=100 * moved,
                             dist=1000 * moved, turn=300 * moved, step=100 * moved)
                state["from"] = 0
                state["down"] = int(name == "walk_floor")
            if name.startswith("survival_"):
                state.update(tr=3, b=40, a=32, r=1200, mi=1, sp=4, mm=50,
                             mp=event.get("current_mp", 43), ph=event.get("player_hp", 20),
                             c=1, ku=3, sw=1, hr=13, sl=event.get("slot_live", 1),
                             di=event.get("slot_disk", 1), ct=event["input_count"], wd=1110, at=1)
            if name in ("survival_attack", "survival_hurt", "walk_switch", "walk_powered"):
                state["event"] = name
                name = "progress"
            rows.append(dict(info, scenario="survival", stage=name, result="PASS", tick=event["tick"],
                             detail=" ".join(f"{key}={value}" for key, value in state.items())))

        def record(key, generation, data=None):
            payload = json.dumps(data).encode() if data else b""
            header = struct.pack("<4sIIQI", b"BNY1", key, generation, 123 if data else 0, len(payload))
            return header + struct.pack("<I", zlib.crc32(header + payload)) + payload

        with tempfile.TemporaryDirectory() as folder:
            profile = Path(folder) / "profile"
            profile.mkdir()
            slot = dict(magic_cookie="BARONYJSONSAVE", game_version=502, gamekey=info["seed"],
                        dungeon_lvl=0, mapseed=0, players=[dict(char_class=7, stats=dict(HP=20))])
            score = dict(classnum=7, dungeonlevel=1, victory=0, killer=1, killer_monster=9,
                         HP=0, completionTime=123)
            a, b = profile / "P000A.BIN", profile / "P000B.BIN"
            a.write_bytes(record(0, 3))
            b.write_bytes(record(0, 4, slot))
            (profile / "P201A.BIN").write_bytes(record(201, 1, dict(scores_list=[score])))
            with redirect_stdout(io.StringIO()):
                check(Path(folder), info, rows, fields)
            for corrupt in [record(0, 4, slot)[:-1], record(1, 4, slot), record(0, 9, slot),
                            record(0, 4), record(0, 4, dict(slot, dungeon_lvl=1))]:
                b.write_bytes(corrupt)
                with self.assertRaises(RuntimeError):
                    check(Path(folder), info, rows, fields)


if __name__ == "__main__":
    unittest.main()
