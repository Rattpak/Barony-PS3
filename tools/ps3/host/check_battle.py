"""Validate a fresh Cleric's shield use, party XP and three controller exits."""
import re
from .test import BASE_CONTENT, check_battle, check_floor


def stages():
    return ["first_frame", "title", "menu", "lobby", "character", "start_map"] + [
        "walk_start", "walk_ladder", "walk_floor"] * 3 + ["quit_request"]


def captures():
    return ["character", "walk_floor-1", "battle_guard", "battle_defeat", "walk_floor-3"]


def check(folder, info, rows, fields, verify_walk):
    if info["seed"] != 371970:
        raise ValueError("battle requires the recorded Cleric seed 371970")
    start = fields(next(row for row in rows if row["stage"] == "start_map"))
    if (start["level"], start["assigned"], start["paused"], start["key"], start["class"]) != (
            0, 1, 0, info["seed"], 5):
        raise ValueError("wrong initial map, Cleric or controller")
    loaded = dict(milestone="start_map", seed=info["seed"], level=0,
                  map_seed=start["mapseed"], tiles_fnv1a=start["tiles"])
    verify_walk(rows, loaded, 0, 3)
    floor = fields(next(row for row in rows if row["stage"] == "walk_floor"))
    reference = dict(milestone="floor", seed=info["seed"], map_seed=floor["mapseed"],
                     tiles_fnv1a=floor["tiles"], level=floor["level"], map_width=floor["w"],
                     map_height=floor["h"], hp=floor["hp"], inventory=floor["inv"],
                     equipped=floor["weapon"])
    reference["class"] = floor["class"]
    if check_floor(reference, BASE_CONTENT, (folder / "tty.log").read_text(errors="replace"), "cleric") != "PASS":
        raise ValueError("missing Cleric reference or seasonal overlay")
    events = []
    current = None
    for row in rows:
        name = row["stage"]
        if name == "progress":
            match = re.search(r"\bevent=((?:walk|battle)_\w+)(?= |$)", row["detail"])
            if not match:
                continue
            name = match[1]
        if not name.startswith(("walk_", "battle_")):
            continue
        st = fields(row)
        if (st["synthetic"], st["assigned"], st["paused"], st["class"], st["key"]) != (1, 1, 0, 5, info["seed"]):
            raise ValueError("missing battle pad, Cleric or seed")
        world = st["level"], st["mapseed"], st["tiles"]
        if name == "walk_start":
            current = world
        elif name in ("walk_ladder", "walk_floor"):
            current = None
        if name.startswith("walk_"):
            if st["s"] or st["ps"] or st["mp"] < 0 or not 0 <= st["p"] <= 2:
                raise ValueError("invalid battle track or resource count")
            if name == "walk_floor" and (st["sc"] != int(st["level"] > 1) or not st["bar"]):
                raise ValueError("unexpected battle spellbook or scroll use")
            event = dict(milestone=name, battle_inputs=st["r"], battle_hits=st["b"],
                         battle_guard_inputs=st["g"])
        else:
            if current != world or st["level"] not in (1, 2):
                raise ValueError("battle outside the active mines")
            event = dict(milestone=name, assigned=st["assigned"], paused=st["paused"], hp=st["hp"],
                         against=st["who"], tick=row["tick"])
            if name == "battle_guard":
                event.update(defending_now=st["up"], battle_guard_inputs=st["g"])
            elif name == "battle_defeat":
                event.update(battle_inputs=st["r"], release_tick=st["rt"], race=st["race"],
                             enemy_hp_before=st["old"], enemy_hp_after=st["end"],
                             old_kills=st["k0"], kills=st["k1"], old_level=st["l0"],
                             experience_level=st["l1"], old_xp=st["xp0"], xp=st["xp1"])
            else:
                raise ValueError("unexpected battle event")
        events.append(event)
    check_battle(events)
    kill = next(e for e in events if e["milestone"] == "battle_defeat")
    gain = (kill["experience_level"] - kill["old_level"]) * 100 + kill["xp"] - kill["old_xp"]
    print(f"PASS battle shield raised, UID {kill['against']} defeated, +{gain} party XP, reached floor 3.")
