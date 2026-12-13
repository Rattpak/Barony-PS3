"""Check DEX scenario events against the Windows reference and inspect captures."""
import json
from pathlib import Path
import re
import sys
import check_split_frame
from host import check_battle, check_citadel, check_lan, check_native, check_soak, check_survival
from host.test import (BASE_CONTENT, SPLIT_STAGES, check_actions, check_action_route,
                       check_floor, check_split, check_split_picks, check_walk)

RELOAD = {"reload", "splitreload", "quiet", "tour", "actions", "walk"}
SPLIT = {"split", "splitreload"}


def stages(scenario):
    if scenario == "nativedeath":
        return check_survival.stages(native=True) + ["native_slot"]
    if scenario in check_native.PAIR:
        # native_profile precedes SDL initialization in the launcher.
        return stages(check_native.PAIR[scenario]) + ["native_slot"]
    if scenario in check_soak.LIMITS:
        return check_soak.stages(scenario)
    if scenario == "battle":
        return check_battle.stages()
    if scenario == "citadel":
        return check_citadel.stages()
    if scenario == "survival":
        return check_survival.stages()
    if scenario in check_lan.LAN:
        return check_lan.stages(scenario)
    require(scenario in RELOAD | {"floor", "split", "journey", "detour"}, "unknown game scenario")
    order = ["first_frame", "title", "menu", "lobby"]
    if scenario in ("journey", "detour"):
        exits = 4 if scenario == "detour" else 11
        return order + ["character", "start_map"] + ["walk_start", "walk_ladder", "walk_floor"] * exits + ["quit_request"]
    if scenario in SPLIT:
        order += ["p1_login", "p2_login"]
    if scenario in RELOAD:
        order += ["reload"]
        if scenario == "quiet":
            order += ["quiet_begin", "quiet_end"]
        if scenario == "tour":
            order += ["tour_floor"] * 11
        if scenario == "walk":
            order += ["walk_start", "walk_ladder", "walk_floor"] * 2
        if scenario == "actions":
            order += [prefix + goal for goal in ("item", "door", "ladder", "ladder", "npc")
                      for prefix in ("uid_", "action_")]
    else:
        order += ["character", "start_map", "floor"]
        order += SPLIT_STAGES if scenario in SPLIT else [
            "movement", "pause", "resume", "disconnect", "reconnect"]
        order += ["inventory", "interaction", "save"]
    return order + ["quit_request"]


def captures(scenario):
    if scenario == "nativedeath":
        return [name for name in check_survival.captures() if name != "survival_hit"]
    if scenario in check_native.PAIR:
        return captures(check_native.PAIR[scenario])
    if scenario in check_soak.LIMITS:
        return check_soak.CAPTURES
    if scenario == "battle":
        return check_battle.captures()
    if scenario == "citadel":
        return check_citadel.captures()
    if scenario == "survival":
        return check_survival.captures()
    if scenario in check_lan.LAN:
        return check_lan.captures(scenario)
    if scenario == "detour":
        return ["character", "walk_floor-1", "walk_floor-s3", "walk_floor-3"]
    if scenario == "journey":
        return ["character", "walk_floor-1", "walk_floor-6", "walk_floor-11"]
    if scenario == "walk":
        return ["reload", "walk_floor-2", "walk_floor-3"]
    if scenario == "actions":
        return ["reload", "uid_item", "uid_door", "uid_ladder-1", "uid_ladder-2", "uid_npc", "action_npc"]
    if scenario == "tour":
        return ["reload", "region05", "region10", "region11"]
    if scenario == "quiet":
        return ["reload", "quiet"]
    if scenario in RELOAD:
        return ["reload"]
    return ["character", "floor"] + (["p2_inventory"] if scenario in SPLIT else []) + ["inventory"]


def require(condition, reason):
    if not condition:
        raise ValueError(reason)

def capture(folder, name, split=False):
    with (folder / (name + ".ppm")).open("rb") as f:
        require(f.readline() == b"P6\n", "not a P6 image")
        w, h = map(int, f.readline().split())
        require((w, h) in {(1920, 1080), (1280, 720), (720, 480), (720, 576)}, "unexpected size")
        require(f.readline() == b"255\n", "unexpected sample depth")
        pixels = f.read()
        require(len(pixels) == 3*w*h, f"{name}: incomplete capture")
        require(len({pixels[i:i+3] for i in range(0, len(pixels), 303)}) >= 20,
                f"{name}: blank or flat capture")
        if split and name in {"floor", "p2_inventory", "inventory", "reload"}:
            check_split_frame.check(name, w, h, pixels)
        return w, h


def fields(row):
    return {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)(?= |$)", row["detail"])}


def verify_split(by_stage, scenario, size, rows=(), require_picks=False):
    # Adapt the compact DEX records to the same checks as the Windows driver.
    events = []
    for name in stages(scenario):
        row = by_stage[name]
        state = fields(row)
        require(state.get("synthetic") == 1, f"{name}: missing scripted input flag")
        event = dict(milestone=name, assigned=state["assigned"], assigned2=state["a2"],
                     controller0=state["c0"], controller1=state["c1"], paused=state["paused"])
        if "mapseed" in state:
            event.update(map_seed=state["mapseed"], width=size[0], height=size[1],
                         split=state["split"], inventory_open=state["ui0"], inventory_open2=state["ui1"],
                         hp2=state["hp2"], inventory2=state["inv2"], equipped2=state["w2"])
            for i in (0, 1):
                match = re.search(rf"\bcam{i}=(\d+),(\d+),(\d+),(\d+)(?= |$)", row["detail"])
                require(match, f"{name}: absent or malformed viewport {i}")
                event[f"camera{i}"] = [int(n) for n in match.groups()]
        if name in {"floor", "save", "reload"}:
            # Reference runs use default Human Barbarians. Only player one unequips.
            require((state["cl2"], state["hp2"], state["inv2"], state["w2"]) == (0, 40, 9, 10),
                    f"{name}: player two differs from the Windows split reference")
        events.append(event)
    check_split(events)
    picks = []
    for row in rows:
        if row["stage"] != "progress":
            continue
        name = re.search(r"\bevent=(p[12]_pick)(?= |$)", row["detail"])
        if name:
            st = fields(row)
            require(st["synthetic"] == 1 and st["level"] == 1, "missing split picking world")
            picks.append(dict(milestone=name[1], **st))
    if require_picks or picks:
        require(scenario == "split", "unexpected split picks on cold load")
        check_split_picks(picks, next(e for e in events if e["milestone"] == "floor"))


def verify_actions(rows, loaded):
    # Keep repeated ladder records in order. Names alone cannot identify a floor.
    events = [loaded]
    for row in rows:
        name = row["stage"]
        if not name.startswith(("uid_", "action_")):
            continue
        st = fields(row)
        require((st["synthetic"], st["assigned"], st["paused"], st["key"]) == (1, 1, 0, loaded["seed"]),
                f"{name}: lost controller, paused or wrong save")
        events.append(dict(milestone=name, target_uid=st["target"], pixel_uid=st["pixel"],
                           resolved_uid=st["resolved"], tooltip_uid=st["tooltip"],
                           target_level=st["at"], before=st["before"], after=st["after"],
                           level=st["level"], map_seed=st["mapseed"], tiles_fnv1a=st["tiles"]))
    check_actions(events)
    check_action_route(events, loaded["seed"])


def verify_walk(rows, loaded, first=1, destination=3, detour=0):
    events = [loaded]
    for row in rows:
        name = row["stage"]
        if name == "progress":
            door = re.search(r"\bevent=(walk_\w+)(?= |$)", row["detail"])
            if not door:
                continue
            name = door.group(1)
            require(name in ("walk_door", "walk_open", "walk_switch", "walk_powered"),
                    "unrecognized navigation progress")
        elif not name.startswith("walk_"):
            continue
        st = fields(row)
        require(st["synthetic"] == st["assigned"] == 1, f"missing pad at {name}")
        events.append(dict(milestone=name, seed=loaded["seed"], target_uid=st["uid"],
                           tooltip_uid=st["tip"], game_key=st["key"], hp=st["hp"],
                           paused=st["paused"], origin=st["from"], descents=st["down"],
                           replans=st["plans"], doors=st["doors"], samples=st["samples"],
                           distance=st["dist"] / 10, turns=st["turn"] / 100,
                           largest_step=st["step"] / 100, level=st["level"],
                           map_seed=st["mapseed"], tiles_fnv1a=st["tiles"]))
        if detour:
            require(st["class"] == 5 and st["mp"] >= 0 and 0 <= st["p"] <= 2,
                    "wrong Cleric or depleted resources")
            events[-1].update(secret=st["s"], from_secret=st["ps"], reports=st["bar"],
                              casts=st["c"], potions=st["p"])
    check_walk(events, destination, first, detour)
    check_action_route(events, loaded["seed"], destination, first, detour)
    if detour:
        trace = events[1:]
        for key in ("reports", "casts", "potions"):
            require(all(b[key] >= a[key] for a, b in zip(trace, trace[1:])), "resource counter decreased")
        require(trace[-1]["reports"] > 0, "no Cleric hotbar input")
        if loaded["seed"] == 123456:
            switches = {e["target_uid"] for e in trace if e["level"] == 2 and e["milestone"] == "walk_powered"}
            require(len(switches) >= 2, "secret gate levers missing")


def check_playthrough(rows, log):
    events = {row["stage"]: fields(row) for row in rows if row["stage"] in {"title", "menu"}}
    require(events["title"]["assigned"] == 0 and events["menu"]["assigned"] == 1,
            "title must bind a new controller and confirm with one press")
    require(log.count("[startup] title confirm ms ") == 1, "missing or repeated title activation")
    casts = re.findall(r"^BNY_SLOW staff=(\d+) valid=(\d+) moved=(\d+)$", log, re.M)
    require(casts == [("1", "1", "1"), ("0", "1", "1")],
            "expected both Slow projectiles to advance on the first tick")
    effects = re.findall(r"^BNY_EFFECTS accepted=(\d+) dropped=(\d+) ambience_full=(\d+) "
                         r"ready=(\d+) hits=(\d+)$", log, re.M)
    require(len(effects) == 1, "missing effect counters")
    accepted, dropped, ambient, ready, hits = map(int, effects[0])
    bank = re.findall(r"^BNY_BANK_PLAYBACK direct=(\d+)$", log, re.M)
    require(accepted and ready == (26 if bank else 22) and hits, "effect preload was not exercised")
    if bank:
        require(len(bank) == 1 and 0 < int(bank[0]) <= hits, "direct playback was not exercised")
    require(not dropped, "gameplay or interface effect dropped during the encounter")
    require(re.search(r"^BNY_AUDIO names=860 tracks=\d+ decoded=\d+ errors=0 blocks=[1-9]\d* late=0$",
                      log, re.M), "audio decoder or output error")
    print(f"PASS first Cross and both Slow casts. Effects accepted={accepted} dropped={dropped} "
          f"ambience_full={ambient} ready={ready} hits={hits}")


def check(folder):
    info = json.loads((folder/"build.json").read_text())
    log = (folder/"tty.log").read_text(encoding="utf-8", errors="replace")
    content = json.loads((folder/"content.json").read_text())["content_sha256"]
    require(content == BASE_CONTENT, "content has no verified reference")
    require("[storage] write " not in log and "[storage] failed" not in log, "profile I/O failure")
    scenario = info["scenario"]
    reload = check_native.PAIR.get(scenario, scenario) in RELOAD
    expected = captures(scenario)
    rows = [json.loads(m) for m in re.findall(r'BNY (\{.+\})', log)]
    order = stages(scenario)
    require([r["stage"] for r in rows if r["stage"] in order] == order, "wrong scenario stage order")
    require(all(r["result"] == "PASS" for r in rows), "unsuccessful milestone")
    require([r["detail"] for r in rows if r["stage"]=="capture"] == expected, "wrong capture stages")
    sizes = {capture(folder, name, scenario in SPLIT) for name in expected}
    require(len(sizes) == 1, "capture dimensions changed between stages")
    if scenario in check_soak.LIMITS:
        return check_soak.check(folder, info, rows, fields)
    if scenario in check_lan.LAN:
        return check_lan.check(folder)
    if scenario == "battle":
        return check_battle.check(folder, info, rows, fields, verify_walk)
    if scenario == "citadel":
        return check_citadel.check(folder, info, rows, fields, verify_walk)
    if scenario == "survival":
        return check_survival.check(folder, info, rows, fields)
    if scenario in check_native.PAIR:
        check_native.check(folder, info, rows, log)
        if scenario == "nativedeath":
            identity = folder / "identity.h"
            if identity.is_file() and "#define BARONY_SLOW_PROBE 1" in identity.read_text():
                check_playthrough(rows, log)
            return check_survival.check(folder, info, rows, fields)
    by_stage = {r["stage"]:r for r in rows}
    def values(name, **expected):
        state = fields(by_stage[name])
        for key, value in dict(synthetic=1, **expected).items():
            require(state.get(key) == value, f"{name} {key} expected {value}, got {state.get(key)}")
        return state
    floor_stage = "reload" if reload else "floor"
    if scenario in ("journey", "detour"):
        start = values("start_map", level=0, assigned=1, paused=0, key=info["seed"])
        verify_walk(rows, dict(seed=info["seed"], milestone="start_map", level=0,
                               map_seed=start["mapseed"], tiles_fnv1a=start["tiles"]), 0,
                    3 if scenario == "detour" else 11, 2 if scenario == "detour" else 0)
        st = fields(next(row for row in rows if row["stage"] == "walk_floor"))
    else:
        st = values(floor_stage, assigned=1, paused=0, key=info["seed"])
    event = dict(seed=info["seed"], milestone=floor_stage, map_seed=st["mapseed"],
                 tiles_fnv1a=st["tiles"], level=st["level"], map_width=st["w"],
                 map_height=st["h"], hp=st["hp"], inventory=st["inv"], equipped=st["weapon"])
    event["class"] = st["class"]
    role = "cleric" if scenario == "detour" else None
    require(check_floor(event, content, log, role) == "PASS", "missing host floor baseline")
    if scenario in SPLIT:
        verify_split(by_stage, scenario, sizes.pop(), rows, info.get("splitPicks", False))
    if scenario == "actions":
        verify_actions(rows, event)
    if scenario == "walk":
        verify_walk(rows, event)
    if scenario == "tour":
        transitions = [fields(row) for row in rows if row["stage"] == "tour_floor"]
        require(len(transitions) == 11, "need ten completed transitions")
        for i, state in enumerate(transitions, 1):
            require(state["level"] == state["saved"] == i, f"wrong autosave at {i}")
            require(state["synthetic"] == 1 and state["key"] == info["seed"] and state["mapseed"] > 0,
                    f"bad seed at {i}")
            require(state["w"] > 0 and state["h"] > 0 and state["hp"] > 0 and state["tiles"] > 0,
                    f"invalid world at {i}")
            require(state["frames"] >= 16 and state["ticks"] >= 50, f"unsettled floor {i}")
        require(len({row["mapseed"] for row in transitions}) == 11, "repeated floor seed")
    if scenario == "quiet":
        quiet = fields(by_stage["quiet_end"])
        require(all(quiet.get(k, 0) > 0 for k in ("frames", "ticks", "ms")),
                "quiet hold missing elapsed frames, simulation ticks or milliseconds")
    if not reload and scenario not in ("journey", "detour"):
        values("start_map", level=0, key=info["seed"])
        if scenario not in SPLIT:
            values("movement", assigned=1)
            values("pause", paused=1)
            values("resume", paused=0)
            values("disconnect", assigned=0, paused=1)
            values("reconnect", assigned=1, paused=0)
        values("inventory", assigned=1, weapon=10)
        values("interaction", weapon=-1)
        values("save", key=info["seed"], weapon=-1, mapseed=st["mapseed"], hp=st["hp"])
    print(f"PASS {scenario} game state, {len(expected)} captures, seed {info['seed']}")

if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--stages":
        print(*stages(sys.argv[2]), sep="\n")
    else:
        check(Path(sys.argv[1]))
