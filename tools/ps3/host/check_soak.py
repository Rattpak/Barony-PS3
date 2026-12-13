"""Independent timed movement, menu, transition and profile checks."""
import hashlib
import importlib.util
import json
from pathlib import Path
import re
from statistics import median
import struct

if __package__:
    from .check_survival import require, read_banks
    from .test import BASE_FLOORS, check_walk
else:
    from check_survival import require, read_banks
    from test import BASE_FLOORS, check_walk


LIMITS = {"soaksmoke": (2, 15000, 5000), "soak": (12, 300000, 30000)}
CYCLE = ["menu", "lobby", "character", "start_map", "soak_inventory", "soak_closed",
         "soak_pause", "soak_resume", "soak_ready", "walk_start", "walk_ladder",
         "walk_floor", "soak_save", "soak_leave"]
EXTRA = {"walk_switch", "walk_powered", "walk_door", "walk_open", "soak_sample"}
CAPTURES = ["character", "walk_floor-1", "reload"]


def resource_checks(log):
    # These seven base creatures have no separate limb file in the verified
    # installation. Reject newly missing or unreadable playable assets.
    optional = re.compile(r"/models/creatures/(rat|slime|scorpion|hologram|monster_unused_[678])/limbs.txt")
    for line in log.replace("\\", "/").splitlines():
        if line.startswith(("BNY_METRICS ", "BNY_LOOP ", "BNY_DRAW ")):
            continue
        if re.search(r"(?i)(?:could not|failed to|unable to|missing|not found|no such file|cannot open)", line):
            if re.search(r"(?i)(?:\.(?:lmp|vox|png|ogg|wav|ttf)\b|/(?:models|images|items|data|lang|maps)/|"
                         r"language file|\[storage\])", line) and not optional.search(line):
                raise RuntimeError(f"resource or profile failure {line[:200]}")


def timing(events, frames, full):
    checkpoints = [e for e in events if e["milestone"] in
                   ("soak_resume", "soak_sample", "soak_ready", "reload", "quit_request")]
    if not full and all("fr" not in e for e in checkpoints):
        return None  # First smoke build predates the cumulative counters.
    previous = None
    lost = ticks = duration = 0
    for event in checkpoints:
        require(all(k in event for k in ("fr", "ran", "lost")), "missing loop totals")
        frame = event["fr"]
        require(0 < frame <= len(frames) and frames[frame - 1].tick == event["tick"],
                "presentation and milestone ticks differ")
        if previous:
            require(all(event[k] >= previous[k] for k in ("fr", "ran", "lost")), "loop totals regressed")
            if event["milestone"] == "soak_sample":
                interval = frames[previous["fr"]:frame]
                delta = event["ran"] - previous["ran"]
                require(interval and delta > 0 and delta == event["tick"] - previous["tick"] and
                        all(f.tick_delta is not None for f in interval) and
                        sum(f.tick_delta for f in interval) == delta, "incomplete movement tick evidence")
                ticks += delta
                lost += event["lost"] - previous["lost"]
                duration += sum(f.dt for f in interval)
        previous = event
    require(duration > 0, "empty movement trace")
    return dict(executed=previous["ran"], discarded=previous["lost"], movement_ticks=ticks,
                movement_discarded=lost, movement_tps=round(1e6 * ticks / duration, 3))


def stages(name):
    return ["first_frame", "title"] + CYCLE * LIMITS[name][0] + ["menu", "lobby", "reload", "quit_request"]


def verify(events, info, profile, dex=False):
    scenario = info["scenario"]
    count, duration, interval = LIMITS[scenario]
    names = [e["milestone"] for e in events]
    expected = ([] if dex else ["start"]) + stages(scenario)
    require([n for n in names if n not in EXTRA] == expected, f"unexpected stages {names}")
    for event in events:
        require(event["run"] == info["run"] and event["build"] == info["build"] and
                event["seed"] == info["seed"] and event["result"] == "PASS" and
                event["scenario"] == (scenario if dex else "new"), "wrong run identity or failed event")
        if "soak" in event:
            event.update({k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", event["soak"])})
    require(all(a["ms"] <= b["ms"] for a, b in zip(events, events[1:])), "time went backwards")
    menus = [i for i, n in enumerate(names) if n == "menu"]
    total, legs, distance = 0, 0, 0
    fingerprints, memory = [], []
    for index, (start, end) in enumerate(zip(menus, menus[1:])):
        cycle = events[start:end]
        check_walk(cycle, 1, 0)
        table = {e["milestone"]: e for e in cycle}
        for e in cycle:
            if "level" in e:
                require(e["game_key"] == info["seed"] and e["class"] == 0 and e["hp"] > 0
                        and e["assigned"] == e["pad"] == 1, "missing controller or character")
            if e["milestone"].startswith("soak_"):
                require(e["slot"] == e["cy"] == index, "wrong slot")
        world = table["start_map"]
        require((world["map_seed"], world["tiles_fnv1a"]) == (0, 3999251325), "wrong start")
        require(not table["soak_inventory"]["shoot"] and table["soak_closed"]["shoot"] and
                table["soak_pause"]["paused"] and not table["soak_resume"]["paused"] and
                table["soak_leave"]["paused"] and table["soak_leave"]["level"] == 1,
                "inventory or pause failed")
        samples = [e for e in cycle if e["milestone"] == "soak_sample"]
        require(len(samples) == duration // interval, "missing activity sample")
        prior = table["soak_resume"]
        for seq, e in enumerate(samples, 1):
            require(e["level"] == 0 and e["shoot"] and not e["paused"] and 0 < e["gap"] <= 2000 and
                    seq * interval <= e["active"] < seq * interval + 251 and
                    e["ms"] - prior["ms"] + 2 >= e["active"] - prior["active"] and
                    e["legs"] > prior["legs"] and e["nm"] > prior["nm"] and
                    e["tick"] > prior["tick"] and e["dist10"] - prior["dist10"] >= interval // 10,
                    f"unverified movement cycle {index} sample {seq}")
            prior = e
        ready = table["soak_ready"]
        require(ready["active"] == prior["active"] and ready["active"] >= duration, "incomplete interval")
        total += ready["active"]
        legs += ready["legs"]
        distance += ready["dist10"]
        memory.append(ready["available"] if dex else ready["private_bytes"])
        for name in ("walk_floor", "soak_save"):
            e = table[name]
            require(e["level"] == 1 and (e["map_seed"], e["tiles_fnv1a"]) == BASE_FLOORS[info["seed"]],
                    "wrong dungeon")
        if dex:
            banks = read_banks(profile, index)
            payload = banks[max(banks)]
        else:
            payload = (profile / "savegames" / f"savegame{index}.baronysave").read_bytes()
        saved = json.loads(payload)
        require(saved["magic_cookie"] == "BARONYJSONSAVE" and saved["game_version"] == 502 and
                saved["gamekey"] == info["seed"] and saved["dungeon_lvl"] == 1 and
                saved["mapseed"] == table["soak_save"]["map_seed"] and
                saved["players"][0]["stats"]["HP"] == table["soak_save"]["hp"], "invalid save")
        fingerprints.append(hashlib.sha256(payload).hexdigest())
    reload = events[names.index("reload")]
    require(reload["slot"] == 0 and reload["cy"] == count and reload["level"] == 1 and
            (reload["map_seed"], reload["tiles_fnv1a"]) == BASE_FLOORS[info["seed"]] and
            reload["game_key"] == info["seed"] and reload["hp"] > 0, "missing original autosave replay")
    require(total >= count * duration and events[-1]["ms"] >= total, "short active time")
    evidence = dict(cycles=count, active_ms=total, corridor_legs=legs, distance=distance / 10,
                    memory=memory, slots=fingerprints)
    if scenario == "soak":
        # On DEX this records available XDR. On Windows it records process
        # private bytes. Exclude the first two menu/level cache warmups.
        drift = median(memory[-3:]) - median(memory[2:5])
        evidence["warm_growth_bytes"] = -drift if dex else drift
    return evidence


def check_folder(folder, info):
    profile = folder / "profile"
    resource_checks((profile / "log.txt").read_text(encoding="utf8", errors="replace"))
    events = [json.loads(row) for row in (profile / "events.jsonl").read_text().splitlines()]
    evidence = verify(events, info, profile)
    hashes = {}
    for name in CAPTURES:
        png = (profile / f"new-{name}.png").read_bytes()
        require(png[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", png[16:24]) == (1280, 720),
                "wrong screenshot")
        hashes[name] = hashlib.sha256(png).hexdigest()
    require(len(set(hashes.values())) == len(hashes), "duplicate screenshot")
    if "evidence" in info:
        require(info["evidence"] == evidence and info["captures"] == hashes, "changed evidence")
    return evidence, hashes


def check(folder, info, rows, fields):
    events = []
    required = set(stages(info["scenario"]))
    for index, row in enumerate(rows):
        name = row["stage"]
        if name == "progress":
            match = re.search(r"\bevent=(\w+)(?= |$)", row["detail"])
            if not match:
                continue
            name = match[1]
        elif name not in required:
            continue
        state = fields(row)
        event = dict(run=row["run"], scenario=row["scenario"], build=row["build"],
                     seed=row["seed"], milestone=name, result=row["result"], tick=row["tick"],
                     ms=state["ms"], assigned=state["assigned"], paused=state["paused"],
                     pad=state["synthetic"])
        if "level" in state:
            event.update(level=state["level"], game_key=state["key"], map_seed=state["mapseed"],
                         tiles_fnv1a=state["tiles"], hp=state["hp"])
            event["class"] = state["class"]
        if name.startswith("walk_"):
            event.update(target_uid=state["uid"], tooltip_uid=state["tip"], origin=state["from"],
                         descents=state["down"], replans=state["plans"], doors=state["doors"],
                         samples=state["samples"], distance=state["dist"] / 10,
                         turns=state["turn"] / 100, largest_step=state["step"] / 100)
        if name.startswith("soak_") or name == "reload":
            for key in ("cy", "slot", "active", "nm", "legs", "dist10", "gap", "shoot"):
                event[key] = state[key]
        if "fr" in state or "ran" in state or "lost" in state:
            require(all(key in state for key in ("fr", "ran", "lost")), "partial loop totals")
            event.update(fr=state["fr"], ran=state["ran"], lost=state["lost"])
        if name == "soak_ready":
            memory = rows[index + 1]
            sample = fields(memory)
            require(memory["stage"] == "progress" and memory["tick"] == row["tick"] and
                    sample["errors"] == 0 and sample["available"] > 0, "missing memory checkpoint")
            event["available"] = sample["available"]
        events.append(event)
    evidence = verify(events, info, folder / "profile", dex=True)
    source = Path(__file__).resolve().parents[3] / "platform/ps3/metrics/summary.py"
    spec = importlib.util.spec_from_file_location("soak_metrics", source)
    metrics = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(metrics)
    log = (folder / "tty.log").read_text(encoding="utf-8-sig", errors="replace")
    resource_checks(log)
    _, frames, dropped = metrics.decode(log.splitlines(), info)
    require(not dropped and not any(f.failures for f in frames), "GPU errors or lost samples")
    evidence["timing"] = timing(events, frames, info["scenario"] == "soak")
    evidence["frame_count"] = len(frames)
    evidence["worst_active_ms"] = max(f.dt for f in frames if f.phase in metrics.ACTIVE) / 1000
    (folder / "soak.json").write_text(json.dumps(evidence, indent=2))
    print(f"PASS {info['scenario']} timed movement and autosave checks", evidence)
