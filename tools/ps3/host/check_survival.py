"""Validate private host and DEX Debug survival traces and post-restart saves."""
import hashlib
import json
import re
import struct
import zlib


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def stages(native=False):
    return ["first_frame", "title", "menu", "lobby", "character", "start_map",
            "walk_start", "walk_ladder", "walk_floor", "survival_ready", "survival_learn",
            "survival_select", "survival_cast", "survival_hit", "survival_death",
            *(["survival_gameover", "survival_settled"] if native else []),
            "survival_permadeath", "survival_restart", "quit_request"]


def captures():
    return ["character", "walk_floor-1", "survival_cast", "survival_hit",
            "survival_permadeath", "survival_restart"]


def verify(events, info, dex=False):
    native = dex and info.get("scenario") == "nativedeath"
    scenario = "nativedeath" if native else "survival" if dex else "new"
    for event in events:
        require(event["run"] == info["run"] and event["scenario"] == scenario
                and event["build"] == info["build"] and event["seed"] == info["seed"],
                "stale run identity")
        require(event["result"] == "PASS", event["milestone"])
    names = [e["milestone"] for e in events]
    expected = stages(native) if dex else ["start"] + stages()
    extra = {"walk_switch", "walk_powered", "walk_door", "walk_open", "survival_attack", "survival_hurt"}
    require([name for name in names if name not in extra] == expected, f"unexpected steps {names}")
    data = {e["milestone"]: e for e in events}
    ready, cast, hit, death, deleted, restart = [data["survival_" + key] for key in
        ("ready", "cast", "hit", "death", "permadeath", "restart")]
    require(all(a["ms"] <= b["ms"] for a, b in zip(events, events[1:])), "event time reversed")
    require(data["start_map"]["level"] == 0 and data["walk_floor"]["level"] == 1 and
            data["walk_ladder"]["target_uid"] == data["walk_ladder"]["tooltip_uid"] != 0,
            "missing real ladder transition")
    for event in events[names.index("start_map"):names.index("survival_restart") + 1]:
        require(event["pad"] == event["assigned"] == 1, "lost controller")
        if "level" in event:
            require(event["class"] == 7 and event["game_key"] == info["seed"], "wrong character")
    require(ready["slot_live"] == ready["slot_disk"] == 1 and ready["hp"] > 0, "missing original slot")
    require(cast["cast_uid"] > 0 and cast["spell"] == 4 and cast["initial_mp"] > cast["current_mp"]
            and data["survival_select"]["current_mp"] == cast["initial_mp"],
            "fireball effect absent")
    require("survival_attack" in names and names.index("survival_cast") < names.index("survival_attack")
            < names.index("survival_hit"), "no attack after cast")
    attack = data["survival_attack"]
    require(attack["target_uid"] == hit["target_uid"] != 0 and hit["swing"] and
            attack["before"] == hit["before"] > hit["after"] and hit["attempts"] > 0 and
            0 < attack["target_distance"] < 15, "melee damage unverified")
    require("survival_hurt" in names and death["hurt"] > 0 and death["player_hp"] <= 0
            and death["cause"] == 1 and death["killer_uid"] > 0,
            "missing incoming damage")
    require(deleted["tick"] > death["tick"] and deleted["input_count"] > death["input_count"],
            "no game-over interval")
    if native:
        opened, settled = data["survival_gameover"], data["survival_settled"]
        require(all(e["slot_live"] == e["slot_disk"] == -1 for e in (death, opened, settled)),
                "premature slot read")
        require(0 <= opened["dp"] <= death["dp"] <= 1 and settled["dp"] == deleted["dp"] == 0,
                "invalid death writer state")
        require(hit["fr"] < death["fr"] < opened["fr"] < settled["fr"] == deleted["fr"] < restart["fr"]
                and death["input_count"] < opened["input_count"] < settled["input_count"],
                "missing gameover updates")
        require(restart["sc"] > 0, "missing native death score")
    else:
        require(death["slot_live"] == death["slot_disk"] == 0, "slot retained at death")
    require(deleted["slot_live"] == deleted["slot_disk"] == 0, "slot retained")
    require(restart["level"] == 0 and restart["player_hp"] > 0 and restart["tick"] < death["tick"]
            and restart["slot_live"] == restart["slot_disk"] == 1,
            "restart missing")
    return dict(cast_uid=cast["cast_uid"], enemy_uid=hit["target_uid"], damage=hit["before"]-hit["after"],
                killer_uid=death["killer_uid"], mp_spent=cast["initial_mp"]-cast["current_mp"],
                decisions=death["input_count"], distance=death["walked"], restart_hp=restart["player_hp"])


def check_folder(folder, info):
    profile = folder / "profile"
    events = [json.loads(line) for line in (profile / "events.jsonl").read_text().splitlines()]
    evidence = verify(events, info)
    log = (profile / "log.txt").read_text(encoding="utf8", errors="replace")
    require("items.json hash verified successfully." in log and
            "deleting savegame" in log and "shutting down SDL and its subsystems..." in log and
            "[PhysFS]: De-initializing..." in log, "missing data, deletion or shutdown evidence")
    captures = {}
    for name in ("cast", "hit", "permadeath", "restart"):
        path = profile / ("new-survival_" + name + ".png")
        require(path.is_file() and path.stat().st_size > 1024, f"missing capture {name}")
        with path.open("rb") as image:
            header = image.read(24)
        require(header[:8] == b"\x89PNG\r\n\x1a\n" and
                struct.unpack(">II", header[16:]) == (1280, 720), f"invalid image {name}")
        with path.open("rb") as f:
            captures[name] = hashlib.file_digest(f, "sha256").hexdigest()
    require(len(set(captures.values())) == 4, "duplicate captures")
    if info.get("captures"):
        require(captures == info["captures"], "captures differ from the original run")
    def read_file(name):
        return (profile / "savegames" / name).read_bytes()
    verify_restart(read_file("savegame0.baronysave"), read_file("scores.json"), info, evidence)
    if info.get("evidence", {}).get("fresh_slot_sha256"):
        require(evidence == info["evidence"], "profile or event data changed after the test")
    return evidence, captures


def verify_restart(slot, scores, info, evidence):
    fresh = json.loads(slot)
    hero = fresh["players"][0]
    require(fresh["gamekey"] == info["seed"] and fresh["game_version"] == 502 and
            fresh["magic_cookie"] == "BARONYJSONSAVE" and fresh["dungeon_lvl"] == 0 and
            fresh["mapseed"] == 0 and hero["char_class"] == 7 and
            hero["stats"]["HP"] == evidence["restart_hp"], "dead slot or wrong restart on disk")
    entries = json.loads(scores)["scores_list"]
    require(len(entries) == 1, "expected one new score")
    score = entries[0]
    require(score["classnum"] == 7 and score["dungeonlevel"] == 1 and score["victory"] == 0 and
            score["killer"] == 1 and score["HP"] == 0 and score["completionTime"] > 0,
            "incorrect score after death")
    evidence.update(score_time=score["completionTime"], killer_type=score["killer_monster"],
                    fresh_slot_sha256=hashlib.sha256(slot).hexdigest(),
                    scores_sha256=hashlib.sha256(scores).hexdigest())


def read_banks(profile, key):
    banks = {}
    for suffix in "AB":
        path = profile / f"P{key:03}{suffix}.BIN"
        if not path.exists():
            continue
        require(path.resolve() == path.absolute(), "redirected profile file")
        require(28 <= path.stat().st_size <= 28 + 4 * 1024 * 1024, "invalid bank size")
        raw = path.read_bytes()
        magic, actual, generation, stamp, length, crc = struct.unpack_from("<4sIIQII", raw)
        require(magic == b"BNY1" and actual == key and generation > 0 and length == len(raw) - 28
                and bool(length) == bool(stamp), f"bad profile header {path.name}")
        require(zlib.crc32(raw[28:], zlib.crc32(raw[:24])) == crc, f"bad profile CRC {path.name}")
        require(generation not in banks or banks[generation] == raw[28:], "divergent duplicate banks")
        banks[generation] = raw[28:]
    require(banks and banks[max(banks)], f"no live record for slot {key}")
    return banks


def decode_rows(rows, fields):
    events = []
    for row in rows:
        name = row["stage"]
        if name == "progress":
            match = re.search(r"\bevent=(\w+)(?= |$)", row["detail"])
            if not match:
                continue
            name = match[1]
        elif name not in stages(row["scenario"] == "nativedeath"):
            continue
        s = fields(row)
        event = dict(run=row["run"], scenario=row["scenario"], build=row["build"], seed=row["seed"],
                     milestone=name, tick=row["tick"], result=row["result"], ms=s["ms"],
                     assigned=s["assigned"], pad=s["synthetic"], paused=s["paused"])
        if "level" in s:
            event.update(level=s["level"], game_key=s["key"], map_seed=s["mapseed"],
                         tiles_fnv1a=s["tiles"], hp=s["hp"])
            event["class"] = s["class"]
        if name.startswith("walk_"):
            event.update(target_uid=s["uid"], tooltip_uid=s["tip"], origin=s["from"],
                         descents=s["down"], replans=s["plans"], doors=s["doors"],
                         samples=s["samples"], distance=s["dist"] / 10,
                         turns=s["turn"] / 100, largest_step=s["step"] / 100)
        if name.startswith("survival_"):
            if row["scenario"] == "nativedeath":
                event.update(fr=s["fr"], dp=s["dp"], sc=s["sc"])
            event.update(target_uid=s["tr"], before=s["b"], after=s["a"], target_distance=s["r"] / 100,
                         cast_uid=s["mi"], spell=s["sp"], initial_mp=s["mm"], current_mp=s["mp"],
                         player_hp=s["ph"], cause=s["c"], killer_uid=s["ku"], swing=s["sw"],
                         hurt=s["hr"], slot_live=s["sl"], slot_disk=s["di"], input_count=s["ct"],
                         walked=s["wd"] / 10, attempts=s["at"])
        events.append(event)
    return events


def check(folder, info, rows, fields):
    from .test import BASE_FLOORS, check_walk
    events = decode_rows(rows, fields)
    evidence = verify(events, info, dex=True)
    check_walk(events, 1, 0)
    world = {e["milestone"]: (e["map_seed"], e["tiles_fnv1a"]) for e in events if "map_seed" in e}
    require(world["start_map"] == world["survival_restart"] == (0, 3999251325),
            "wrong original or restarted map")
    require(world["walk_floor"] == BASE_FLOORS.get(info["seed"]), "wrong generated dungeon")
    if info.get("scenario") == "nativedeath":
        names = [row["stage"] for row in rows]
        require("capture" not in names[names.index("survival_hit"):names.index("survival_permadeath")],
                "capture interrupted death interval")
        data = {e["milestone"]: e for e in events}
        death, opened, settled, deleted, restart = [data["survival_" + n] for n in
            ("death", "gameover", "settled", "permadeath", "restart")]
        print(f"PASS nativedeath seed {info['seed']} pending death/open {death['dp']}/{opened['dp']} "
              f"death to open {opened['ms']-death['ms']} ms ({opened['fr']-death['fr']} frames) "
              f"open to settled {settled['ms']-opened['ms']} ms "
              f"cold checks {deleted['ms']-settled['ms']} ms score ticks {restart['sc']}")
        return
    slots = read_banks(folder / "profile", 0)
    scores = read_banks(folder / "profile", 201)
    require(len(slots) == 2 and max(slots) == min(slots) + 1, "incomplete restart journal")
    for payload in slots.values():
        if payload:
            verify_restart(payload, scores[max(scores)], info, evidence)
    print(f"PASS survival DEX Debug seed {info['seed']} damage {evidence['damage']} "
          f"MP spent {evidence['mp_spent']} restarted generation {max(slots)}")
