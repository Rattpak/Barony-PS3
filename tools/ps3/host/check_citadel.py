"""Verify an uninterrupted fresh Cleric to the Herx arena, prior to fighting."""
from .test import BASE_CONTENT, check_floor


def stages():
    return ["first_frame", "title", "menu", "lobby", "character", "start_map"] + [
        "walk_start", "walk_ladder", "walk_floor"] * 20 + ["quit_request"]


def captures():
    return ["character"] + [f"walk_floor-{n}" for n in (1, 6, 11, 16, 20)]


def summons(seed, arrivals):
    if seed not in (613018, 613009):
        raise ValueError("citadel requires the recorded Cleric seed 613018 or 613009")
    if [s["level"] for s in arrivals] != list(range(1, 21)):
        raise ValueError("incomplete citadel arrivals")
    used = 0
    for row in arrivals:
        floor = row["level"] - 1
        # The first scroll is used on 1 for 613009. A second is optional
        # from 6 if the follower dies. On both routes, use one on every
        # floor from 16 while any remain. Logs here are sampled on arrival.
        if floor >= 16 or (seed == 613009 and floor == 1):
            allowed = {min(used + 1, 3)}
        elif seed == 613009 and floor >= 6 and used == 1:
            allowed = {1, 2}
        else:
            allowed = {used}
        if row["sc"] not in allowed:
            raise ValueError(f"unexpected citadel summoning counter after {floor}")
        used = row["sc"]


def check(folder, info, rows, fields, verify_walk):
    if info["seed"] not in (613018, 613009):
        raise ValueError("citadel requires the recorded Cleric seed 613018 or 613009")
    start = fields(next(row for row in rows if row["stage"] == "start_map"))
    if (start["level"], start["assigned"], start["paused"], start["key"], start["class"]) != (
            0, 1, 0, info["seed"], 5):
        raise ValueError("wrong citadel starting character, pad or floor")
    loaded = dict(milestone="start_map", seed=info["seed"], level=0,
                  map_seed=start["mapseed"], tiles_fnv1a=start["tiles"])
    verify_walk(rows, loaded, 0, 20)
    track = [fields(row) for row in rows if row["stage"].startswith("walk_") or
             (row["stage"] == "progress" and "event=walk_" in row["detail"])]
    for s in track:
        if (s["class"] != 5 or s["s"] or s["ps"] or s["mp"] < 0 or s["c"] < 0 or
                not 0 <= s["p"] <= 2 or not 0 <= s["sc"] <= 3):
            raise ValueError("unexpected citadel track, class or consumables")
    for name in ("bar", "c", "p", "sc"):
        if track[0][name] or any(a[name] > b[name] for a, b in zip(track, track[1:])):
            raise ValueError(f"unexpected initial or decreasing {name}")
    arrivals = [fields(row) for row in rows if row["stage"] == "walk_floor"]
    if not arrivals[0]["bar"]:
        raise ValueError("missing Cleric spellbook input")
    summons(info["seed"], arrivals)
    floor = arrivals[0]
    first = dict(milestone="floor", seed=info["seed"], map_seed=floor["mapseed"],
                 tiles_fnv1a=floor["tiles"], level=floor["level"], map_width=floor["w"],
                 map_height=floor["h"], hp=floor["hp"], inventory=floor["inv"],
                 equipped=floor["weapon"])
    first["class"] = floor["class"]
    if check_floor(first, BASE_CONTENT, (folder / "tty.log").read_text(errors="replace"), "cleric") != "PASS":
        raise ValueError("missing Cleric reference or seasonal overlay")
    print(f"PASS citadel 20 ordinary descents to Herx arena, HP {arrivals[-1]['hp']}, "
          f"{arrivals[-1]['doors']} doors. Boss fight not included.")
