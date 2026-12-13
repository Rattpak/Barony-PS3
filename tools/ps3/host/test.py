"""Stage read-only inputs and exercise a disposable Windows game profile."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import time
import uuid


ROOT = Path(__file__).resolve().parents[3]
OUT = ROOT / "out/ps3"
CONTENT = OUT / "host/content"
FOLDERS = ("books", "data", "fonts", "images", "items", "lang", "maps", "models",
           "music", "sound", "themes")
FILES = ("npcnames-female.txt", "npcnames-male.txt", "playernames-female.txt",
         "playernames-male.txt", "gamecontrollerdb.txt")
EXCLUDE = {"tutorial_scores.json", "compiled_books.json", "steam_autocloud.vdf"}
BASE_CONTENT = "a6171fd6f5c3ee1e5b1763061bf6ead3fd1d4636de62337e1f2511ed69637636"
# Values recorded with the unmodified little-endian readers and RNG. Do not
# update these to match a newly produced run without investigating divergence.
BASE_FLOORS = {371970: (784521445, 3801358116), 123456: (191371954, 1086411152),
               613018: (664928541, 2619249186), 613009: (1324888631, 1314348376)}
# Windows ladder destinations after restoring the first-floor save.
ACTION_FLOORS = {
    371970: [(227469843, 367679013), (845287730, 3055156014)],
    123456: [(735330193, 4032884583), (1756939922, 3846928561)],
    613018: [(1107279649, 4148637354), (437402068, 3194329524)],
    613009: [(600522573, 898240008), (810725400, 295590067)],
}
# Additional Windows destinations from the extended runs listed in HOST.md.
WALK_FLOORS = {
    371970: [(525107529, 3556794392), (356469597, 3508113558), (1580988829, 905715425),
             (2014002383, 4234092997), (1509557348, 2817920272), (2104788964, 1250636132)],
    123456: [(1131425586, 3693121738), (1381718070, 3508113558), (391231811, 1311915079),
             (988859355, 2684611698), (966906357, 3128323496), (1553512651, 888287575),
             (2013038818, 3868845147), (142650003, 2945034519), (909945571, 257633240),
             (828425400, 1473507677), (348782988, 3537969817), (276857898, 4193597696),
             (865250768, 3037665836), (600246633, 4209754445)],
    # Full ordinary Cleric route.
    613018: [(1722268091, 2396908083), (1480744835, 3508113558), (1819932392, 1401147555),
             (1045341413, 1647835001), (1604387115, 214027409), (1708278301, 4232045250),
             (1913712684, 3868845147), (81807131, 703117191), (72739806, 745411249),
             (1205566520, 2092989608), (1122116005, 3450958426), (256099916, 4193597696),
             (1059788299, 2754300611), (311457106, 2229946064), (306547827, 3932864171),
             (18194044, 1915470773), (103273307, 3775177131)],
    # Alternate route verified with the level preview.
    613009: [(2053572313, 2176127811), (1358983174, 3508113558), (1713257630, 968683311),
             (1211740662, 2518849848), (1284424919, 2715149991), (1172938997, 3409231511),
             (1459300130, 3868845147), (684052153, 2948216415), (1446331562, 3833731034),
             (762240190, 3340257776), (479447869, 1769326942), (106764451, 4193597696),
             (45512418, 374047518), (211376564, 544000535), (1370803129, 519250530),
             (13713497, 397969665), (839598111, 3775177131)],
}
SECRET_FLOORS = {(123456, 3): (993693942, 3852967263)}
SPLIT_STAGES = ["split_view", "p1_moved", "p2_moved", "p2_inventory",
                "p2_disconnect", "p2_reconnect", "p1_disconnect", "p1_reconnect",
                "p2_inventory_reopened"]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def archive(exe, build):
    """Preserve an immutable local binary, dependencies and symbols before launching."""
    hashes = {name: record["sha256"].lower() for name, record in build["files"].items()
              if name == exe.name or name.lower().endswith(".dll")}
    for ext in (".map", ".pdb"):
        artifact = exe.with_suffix(ext)
        if ext == ".map" or build["configuration"] != "Release":
            hashes[artifact.name] = digest(artifact)
    fingerprint = hashlib.sha256(json.dumps(hashes, sort_keys=True).encode()).hexdigest()
    folder = OUT / "host/archive" / fingerprint
    if folder.resolve() != folder:
        raise RuntimeError("refusing a redirected binary archive")
    folder.mkdir(parents=True, exist_ok=True)
    for name, expected in hashes.items():
        target = folder / name
        if target.resolve() != target or target.parent != folder:
            raise RuntimeError(f"invalid archive path {name}")
        if not target.exists():
            shutil.copyfile(exe.parent / name, target)
        if digest(target) != expected:
            raise RuntimeError(f"archive hash mismatch for {name}")
    return folder / exe.name, hashes


def check_floor(event, content, log, expedition=None):
    seed = event["seed"]
    if seed not in BASE_FLOORS:
        return "UNTESTED"
    map_seed, checksum = BASE_FLOORS[seed]
    if event["map_seed"] != map_seed:
        raise RuntimeError(f"seed {seed}: expected map seed {map_seed}, got {event['map_seed']}")
    # Other data versions and seasonal overlays need their own baseline.
    if content != BASE_CONTENT or "/themes/merry/" not in log.replace("\\", "/"):
        return "UNTESTED"
    expected = dict(tiles_fnv1a=checksum, level=1, map_width=40, map_height=40,
                    hp=40, inventory=9, equipped=10 if event["milestone"] == "floor" else -1)
    expected["class"] = 0
    if expedition == "cleric":
        expected.update({"class": 5, "inventory": 9, "equipped": 9, "hp": 30})
    elif expedition == "wizard":
        expected.update({"class": 7, "inventory": 12, "equipped": 1, "hp": 20})
    elif expedition == "ninja":
        expected.update({"class": 11, "inventory": 11, "equipped": 187, "hp": 35})
    for key, value in expected.items():
        if event[key] != value:
            raise RuntimeError(f"seed {seed}: expected {key} {value}, got {event[key]}")
    return "PASS"


def check_split_picks(picks, floor):
    if [row["milestone"] for row in picks] != ["p1_pick", "p2_pick"]:
        raise RuntimeError("missing, repeated or unordered split selection")
    for i, row in enumerate(picks):
        x, y, w, h = floor[f"camera{i}"]
        if (row["directed"] != 1 or row["assigned"] != 1 or row["paused"] or row["player"] != i
                or not row["target"] or row["target"] != row["resolved"] or not row["pixel"]
                or row["us"] < 0 or (row["px"], row["py"]) != (x + w // 2, y + h // 2)):
            raise RuntimeError(f"wrong selection in split viewport {i}")
    if any(picks[0][key] == picks[1][key] for key in ("target", "pixel")):
        raise RuntimeError("stale selection across views")


def check_split(events):
    by_name = {event["milestone"]: event for event in events}
    if by_name["p1_login"]["assigned"] != 1 or by_name["p1_login"]["assigned2"] != 0:
        raise RuntimeError("first pad claimed the wrong player")
    if by_name["p2_login"]["assigned"] != 1 or by_name["p2_login"]["assigned2"] != 1:
        raise RuntimeError("the two players did not sign in separately")
    for event in events:
        if "map_seed" not in event:
            continue
        label = event["milestone"]
        expected = [int(label != "p1_disconnect"), int(label != "p2_disconnect")]
        ids = event["controller0"], event["controller1"]
        if ([event["assigned"], event["assigned2"]] != expected or ids[0] == ids[1]
                or [int(i >= 0) for i in ids] != expected):
            raise RuntimeError(f"split assignment changed at {label}")
        if event["paused"] != int(0 in expected):
            raise RuntimeError(f"split pause state incorrect at {label}")
        if event.get("split") != 1 or event["hp2"] <= 0 or not event["inventory2"]:
            raise RuntimeError(f"second player missing at {label}")
        a, b = event["camera0"], event["camera1"]
        for x, y, w, h in (a, b):
            if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > event["width"] or y + h > event["height"]:
                raise RuntimeError(f"split viewport out of bounds at {label}")
        if all(a[i] + a[i + 2] > b[i] and b[i] + b[i + 2] > a[i] for i in (0, 1)):
            raise RuntimeError(f"split viewports overlap at {label}")
    if "floor" in by_name:
        for label, owner in (("p2_inventory", 1), ("p2_inventory_reopened", 1), ("inventory", 0)):
            event = by_name[label]
            if [event["inventory_open"], event["inventory_open2"]] != [1 - owner, owner]:
                raise RuntimeError(f"inventory focus leaked at {label}")
        if by_name["save"]["equipped2"] != by_name["floor"]["equipped2"]:
            raise RuntimeError("player one equipment action changed player two")


def check_quiet(events):
    by_name = {event["milestone"]: event for event in events}
    loaded, begin, end = (by_name[key] for key in ("reload", "quiet_begin", "quiet_end"))
    warm_ticks = begin["tick"] - loaded["tick"]
    ticks, elapsed = end["tick"] - begin["tick"], end["ms"] - begin["ms"]
    if warm_ticks < 120 or begin["ms"] - loaded["ms"] < 3000:
        raise RuntimeError("quiet warmup shorter than 120 ticks or three seconds")
    if ticks <= 0 or elapsed < 30000 or end["quiet_frames"] <= 0 or begin["paused"] or end["paused"]:
        raise RuntimeError("quiet interval did not advance continuously for 30 seconds")
    if any(begin[key] != end[key] for key in ("level", "map_seed", "x", "y")):
        raise RuntimeError("player moved during quiet interval")
    return dict(warm_ticks=warm_ticks, ticks=ticks, elapsed_ms=elapsed,
                frames=end["quiet_frames"], camera_begin=begin["camera"], camera_end=end["camera"])


def itinerary(first, destination, detour=0):
    """Game track and level index. A secret return can reuse the same index."""
    if detour and (detour not in (2, 3, 5, 7, 8, 11, 13, 16, 18) or
                   detour < first or destination < {5: 7, 18: 21}.get(detour, detour + 1)):
        raise ValueError("invalid alternate route for selected floors")
    # The unmodified Herx midpoint scene loads Hamlet directly.
    if destination == 25 and not detour and first <= 20:
        return [(level, False) for level in range(first, 21)] + [(25, False)]
    if destination > (24 if detour == 18 else 20):
        raise ValueError("route ends at boss arrival")
    path = []
    for level in range(first, destination + 1):
        if (detour == 5 and level == 6) or (detour == 18 and level in (19, 20)):
            continue
        path.append((level, False))
        if detour and level == detour:
            path.append((level + 1, True))
            if detour in (5, 18):
                path.append((level + 2, True))
    return path


def exit_label(level, secret, detour):
    if secret:
        return "walk_ladder" if level in (3, 4, 6, 19) else "walk_portal"
    return "walk_portal" if (level == detour and detour >= 5) or level >= 20 else "walk_ladder"


def check_walk(events, destination=3, first=1, detour=0):
    trace = [e for e in events if e["milestone"].startswith("walk_")]
    steps = [e["milestone"] for e in trace]
    index = doors = 0
    previous = next(e for e in events if e["milestone"] == ("reload" if first else "start_map"))
    if previous["level"] != first or not previous["tiles_fnv1a"]:
        raise RuntimeError("invalid initial map")
    if not first and not any(e["milestone"] == "walk_powered" and e["level"] == 0 for e in trace):
        raise RuntimeError("start-map switch was not activated")
    path = itinerary(first, destination, detour)
    for ordinal, ((level, secret), (following, next_secret)) in enumerate(zip(path, path[1:])):
        if steps[index:index + 1] != ["walk_start"] or trace[index]["level"] != level:
            raise RuntimeError(f"missing navigation start on floor {level}")
        start = trace[index]
        if (start["origin"] != level or start["descents"] != ordinal or
                start.get("secret", 0) != secret or start.get("from_secret", 0) != secret or
                any(start[key] != previous[key] for key in ("map_seed", "tiles_fnv1a"))):
            raise RuntimeError("wrong walk origin")
        index += 1
        while index < len(steps) and steps[index] in ("walk_door", "walk_switch"):
            if steps[index] == "walk_switch":
                if steps[index:index + 2] != ["walk_switch", "walk_powered"]:
                    raise RuntimeError("switch did not power on")
                switch, powered = trace[index:index+2]
                if (not switch["target_uid"] or switch["target_uid"] != switch["tooltip_uid"] or
                        powered["target_uid"] != switch["target_uid"] or
                        switch["level"] != level or powered["level"] != level):
                    raise RuntimeError("wrong lever or active prompt")
                index += 2
                continue
            if steps[index:index + 2] != ["walk_door", "walk_open"]:
                raise RuntimeError("door interaction failed")
            door, opened = trace[index:index+2]
            if (door["target_uid"] <= 0 or door["target_uid"] != door["tooltip_uid"] or
                    opened["target_uid"] != door["target_uid"] or door["doors"] != doors or
                    opened["doors"] != doors + 1 or door["level"] != level or opened["level"] != level):
                raise RuntimeError("door prompt or open count changed")
            doors += 1
            index += 2
        name = exit_label(level, secret, detour)
        if steps[index:index + 2] != [name, "walk_floor"]:
            raise RuntimeError("ladder or portal interaction failed")
        use, arrived = trace[index:index+2]
        if (not use["target_uid"] or use["tooltip_uid"] != use["target_uid"] or
                use["level"] != level or arrived["level"] != following or use["doors"] != doors or
                use.get("secret", 0) != secret or arrived.get("secret", 0) != next_secret or
                arrived.get("from_secret", 0) != secret or use.get("portal", 0) != (name == "walk_portal") or
                use["target_uid"] != arrived["target_uid"] or arrived["doors"] != doors or
                arrived["descents"] != ordinal + 1 or arrived["origin"] != level or
                arrived["map_seed"] == use["map_seed"] or arrived["tiles_fnv1a"] == use["tiles_fnv1a"]):
            raise RuntimeError("missing matching ladder or wrong destination")
        if (use["distance"] - start["distance"] < 16 or use["turns"] <= start["turns"] or
                use["samples"] - start["samples"] < 10 or not 0 < arrived["largest_step"] <= 20 or
                not 1 <= arrived["replans"] - start["replans"] <= 16):
            raise RuntimeError("no continuous navigation evidence")
        previous = arrived
        index += 2
    if index != len(trace) or any(e["paused"] or e["hp"] <= 0 or e["game_key"] != e["seed"] for e in trace):
        raise RuntimeError("unexpected navigation events")
    return steps


PACK_STAGES = ["pack_ready", "pack_removed", "pack_restored", "pack_open",
               "pack_target", "pack_ate", "pack_closed"]


def check_pack(events):
    rows = [e for e in events if e["milestone"].startswith("pack_")]
    if [e["milestone"] for e in rows] != PACK_STAGES:
        raise RuntimeError("missing inventory actions")
    first = rows[0]
    if (not first["food_uid"] or not first["shield_uid"] or first["food_uid"] == first["shield_uid"] or
            any(e["food_uid"] != first["food_uid"] or e["shield_uid"] != first["shield_uid"] or
                e["level"] != 5 or e["map_seed"] != first["map_seed"] or e["class"] != 5 or
                e["hp"] <= 0 or e["paused"] or not e["assigned"] for e in rows)):
        raise RuntimeError("wrong inventory item, class, map or focus")
    if ([e["shield_on"] for e in rows] != [1, 0, 1, 1, 1, 1, 1] or
            [e["inventory_open"] for e in rows] != [0, 0, 0, 1, 1, 1, 0] or
            [e["food_count"] for e in rows] != [1, 1, 1, 1, 1, 0, 0] or
            rows[5]["hunger"] <= rows[4]["hunger"] or not rows[4]["pack_moves"] or
            any(b["pack_inputs"] <= a["pack_inputs"] for a, b in zip(rows, rows[1:]))):
        raise RuntimeError("incomplete shield, cursor or food action")


BOSS_STAGES = ["boss_spotted", "boss_hit", "boss_fallen", "boss_story"]


BATTLE_STAGES = ["battle_guard", "battle_defeat"]


def check_battle(events):
    trace = [e for e in events if e["milestone"].startswith("walk_")]
    proof = [e for e in events if e["milestone"].startswith("battle_")]
    if sorted(e["milestone"] for e in proof) != sorted(BATTLE_STAGES):
        raise RuntimeError("missing or duplicated battle evidence")
    guard, kill = (next(e for e in proof if e["milestone"] == key) for key in BATTLE_STAGES)
    if (any(e["against"] <= 0 or e["hp"] <= 0 or e["paused"] or not e["assigned"] for e in proof)
            or not guard["defending_now"] or not guard["battle_guard_inputs"]):
        raise RuntimeError("missing shield defense against live opponent")
    if (kill["enemy_hp_before"] <= 0 or kill["enemy_hp_after"] > 0 or not kill["battle_inputs"] or
            kill["old_kills"] + 1 != kill["kills"] or not 0 < kill["tick"] - kill["release_tick"] <= 10 or
            not 0 <= kill["experience_level"] - kill["old_level"] <= 1 or
            (kill["experience_level"] - kill["old_level"]) * 100 + kill["xp"] <= kill["old_xp"]):
        raise RuntimeError("missing monster defeat or gained experience")
    for key in ("battle_inputs", "battle_hits", "battle_guard_inputs"):
        if not trace or trace[0][key] or any(b[key] < a[key] for a, b in zip(trace, trace[1:])):
            raise RuntimeError(f"invalid counter {key}")


def check_boss(events):
    rows = [e for e in events if e["milestone"].startswith("boss_")]
    if [e["milestone"] for e in rows] != BOSS_STAGES:
        raise RuntimeError("missing Herx encounter states")
    start, hit, fallen, story = rows
    if (not start["boss_uid"] or start["boss_hp"] <= 0 or hit["boss_hp"] >= start["boss_hp"] or
            fallen["boss_hp"] > 0 or story["boss_hp"] > 0 or not fallen["boss_inputs"] or
            any(e["level"] != 20 or e["hp"] <= 0 for e in (start, hit, fallen)) or
            any(b["boss_inputs"] < a["boss_inputs"] for a,b in zip(rows, rows[1:])) or
            any(e["boss_uid"] != start["boss_uid"] or e["boss_initial"] != start["boss_hp"]
                for e in rows)):
        raise RuntimeError("inconsistent Herx health, UID or pad inputs")
    indices = [events.index(e) for e in rows]
    portals = [i for i, e in enumerate(events)
               if e["milestone"] == "walk_portal" and e["level"] == 20]
    if (len(portals) != 1 or not indices[2] < portals[0] < indices[3] or
            indices[3]+1 >= len(events) or events[indices[3]+1]["milestone"] != "walk_floor" or
            events[indices[3]+1]["level"] != 25):
        raise RuntimeError("wrong Herx portal or story order")


def check_expedition(events, role):
    expected = {"cleric": 5, "barbarian": 0, "ninja": 11, "wizard": 7}[role]
    trace = [e for e in events if e["milestone"].startswith("walk_")]
    fields = ("casts", "potions", "hotbar_inputs", "experience_level")
    if role == "wizard":
        fields += ("spell_reports", "last_projectile")
        if any(e["casts"] > e["spell_reports"] or bool(e["casts"]) != bool(e["last_projectile"])
               for e in trace):
            raise RuntimeError("invalid Wizard projectile evidence")
    if not trace or any(e["class"] != expected or e["secret"] not in (0, 1) or e["mana"] < 0 or
                        e["hunger"] <= 0 or e["potions"] > 2 for e in trace):
        raise RuntimeError("unexpected expedition character or resource state")
    for key in fields:
        if any(b[key] < a[key] for a, b in zip(trace, trace[1:])):
            raise RuntimeError(f"decreased expedition counter {key}")
    if role in ("cleric", "wizard") and not trace[-1]["hotbar_inputs"]:
        raise RuntimeError("missing spellbook hotbar interaction")


def check_actions(events):
    trace = [e for e in events if e["milestone"].startswith(("uid_", "action_"))]
    ladders = sum(e["milestone"] == "uid_ladder" for e in trace)
    goals = ["item", "door"] + ["ladder"] * ladders + ["npc"]
    order = [prefix + goal for goal in goals for prefix in ("uid_", "action_")]
    if [e["milestone"] for e in trace] != order:
        raise RuntimeError("missing or reordered world actions")
    level = 1
    previous = next(e for e in events if e["milestone"] == "reload")
    for target, effect in zip(trace[::2], trace[1::2]):
        uid = target["target_uid"]
        if (uid <= 0 or target["pixel_uid"] <= 0 or uid != target["resolved_uid"] or
                uid != target["tooltip_uid"] or target["after"] != -1 or
                (target["milestone"] != "uid_npc" and uid != target["pixel_uid"]) or
                any(target[k] != effect[k] for k in ("target_uid", "pixel_uid", "resolved_uid",
                                                     "tooltip_uid", "target_level")) or
                target["level"] != level or target["target_level"] != level):
            raise RuntimeError(f"wrong selection at {target['milestone']}")
        if target["before"] != effect["before"] or effect["after"] <= effect["before"]:
            raise RuntimeError(f"missing gameplay change at {effect['milestone']}")
        descent = target["milestone"] == "uid_ladder"
        for field in ("map_seed", "tiles_fnv1a"):
            if (not target[field] or not effect[field] or previous[field] != target[field]
                    or (target[field] != effect[field]) != descent):
                raise RuntimeError(f"inconsistent {field} at {effect['milestone']}")
        if descent:
            if (effect["before"], effect["after"]) != (level, level + 1):
                raise RuntimeError("wrong ladder destination")
            level += 1
        if effect["level"] != level:
            raise RuntimeError(f"unexpected floor after {effect['milestone']}")
        previous = effect
    return order, ladders


def map_seeds(seed, destination):
    """Mirror BaronyRNG's map stream without touching any game RNG."""
    state = list(range(256))
    key = seed.to_bytes(4, "little")
    j = 0
    for i in range(256):
        j = (j + state[i] + key[i % 4]) & 255
        state[i], state[j] = state[j], state[i]
    i = j = 0
    result = []
    for _ in range(destination + 1):
        value = 0
        for shift in range(0, 32, 8):
            i = (i + 1) & 255
            j = (j + state[i]) & 255
            state[i], state[j] = state[j], state[i]
            value |= state[(state[i] + state[j]) & 255] << shift
        result.append(value & 0x7fffffff)
    return result


def check_action_route(events, seed, destination=3, first=1, detour=0):
    route = [(event["map_seed"], event["tiles_fnv1a"]) for event in events
             if event["milestone"] in ("action_ladder", "walk_floor")]
    if not first:
        start = next(e for e in events if e["milestone"] == "start_map")
        if (start["map_seed"], start["tiles_fnv1a"]) != (0, 3999251325):
            raise RuntimeError("unexpected start-map fingerprint")
    known = [BASE_FLOORS[seed]] + ACTION_FLOORS[seed] + WALK_FLOORS.get(seed, [])
    path = itinerary(first, destination, detour)[1:]
    if len(route) != len(path):
        raise RuntimeError("wrong number of destinations")
    seeds = map_seeds(seed, destination + 100)
    for pair, (level, secret) in zip(route, path):
        if secret and (seed, level) in SECRET_FLOORS and pair != SECRET_FLOORS[seed, level]:
            raise RuntimeError(f"seed {seed}: wrong secret destination {pair}")
        if not secret and level <= len(known) and pair != known[level-1]:
            raise RuntimeError(f"seed {seed}: wrong ladder destinations {pair}")
        if pair[0] != seeds[level + 100 * secret] or not pair[1]:
            raise RuntimeError("unexpected map sequence or missing destination fingerprint")


def inputs(root):
    # Never traverse redirected directories or import saves, settings or mod trees.
    def visit(path):
        if path.name.casefold() in EXCLUDE:
            return
        if path.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise RuntimeError(f"unexpected reparse point at {path}")
        if path.is_dir():
            for child in sorted(path.iterdir()):
                yield from visit(child)
        else:
            yield path.relative_to(root)
    for name in FOLDERS + FILES:
        yield from visit(root / name)


def stage(root, reuse):
    # The Windows game also uses physical paths. No links from a writable profile
    # may point into the installed game, even for the supposedly static directories.
    if CONTENT.resolve() != CONTENT or CONTENT.resolve().is_relative_to(root.resolve()):
        raise ValueError("the private data root must be separate from the installation")
    CONTENT.mkdir(parents=True, exist_ok=True)
    if any(p.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT for p in CONTENT.rglob("*")):
        raise RuntimeError("refusing a redirected path in staging")
    fingerprint = hashlib.sha256()
    count = 0
    for rel in inputs(CONTENT if reuse else root):
        src, dst = (CONTENT if reuse else root) / rel, CONTENT / rel
        source_hash = digest(src)
        if not reuse and (not dst.is_file() or digest(dst) != source_hash):
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dst)
            if digest(dst) != source_hash:
                raise RuntimeError(f"staging failed for {rel}")
        fingerprint.update(rel.as_posix().encode() + b"\0" + bytes.fromhex(source_hash))
        count += 1
    if count != sum(1 for p in CONTENT.rglob("*") if p.is_file()):
        raise RuntimeError("unexpected files in staging, use a fresh host/content directory")
    result = {"content_sha256": fingerprint.hexdigest(), "count": count}
    manifest = CONTENT.parent / "content.json"
    if reuse:
        if json.loads(manifest.read_text()) != result:
            raise RuntimeError("staged input fingerprint changed")
    else:
        manifest.write_text(json.dumps(result), encoding="utf8")
    return result


def resume_arrival(source, seed, destination, content):
    """Prove the uninterrupted prefix and copy only its last ordinary autosave."""
    if not re.fullmatch(r"[0-9a-f]{32}", source):
        raise ValueError("expected a private Windows run identifier")
    folder = OUT / "runs" / f"host-{source}"
    report, events, save = (folder / "result.json", folder / "profile/events.jsonl",
                            folder / "profile/savegames/savegame0.baronysave")
    if any(p.resolve() != p for p in (report, events, save)):
        raise ValueError("refusing a redirected source")
    result = json.loads(report.read_text())
    if (result["run"] != source or result["seed"] != seed or result["content_sha256"] != content or
            result["control"] not in ("virtual-ds3-journey", "virtual-ds3-expedition")):
        raise ValueError("run identity, content, seed or control method mismatch")
    rows = [json.loads(line) for line in events.read_text().splitlines()]
    arrival = max(i for i, row in enumerate(rows) if row["milestone"] == "walk_floor")
    prefix = rows[:arrival+1]
    if any(row.get("hp", 1) <= 0 or row["milestone"] == "walk_interrupted" for row in rows[arrival:]):
        raise ValueError("cannot continue a dead character")
    first = prefix[-1]["level"]
    if not 2 <= first < destination or any(
            r["run"] != source or r["build"] != result["exe_sha256"] or r["seed"] != seed or
            r["scenario"] != "new" or r["result"] != "PASS" or r.get("pad") != 1 for r in prefix):
        raise ValueError("invalid prefix for continuation")
    if any(row.get("secret") for row in prefix):
        raise ValueError("continuation requires a regular-track prefix")
    check_walk(prefix, first, 0)
    check_action_route(prefix, seed, first, 0)
    if not save.is_file() or not save.stat().st_size:
        raise RuntimeError("no surviving autosave")
    return prefix[-1], save


def run(args):
    if not 1 <= args.seed <= 2**31 - 1:
        raise ValueError("seed must fit the game's positive 32-bit atoi input")
    exe = OUT / "host/build" / args.configuration / "barony_scenario.exe"
    if not exe.is_file():
        raise RuntimeError("Run tools/ps3/build-host.ps1 -Scenario first")
    manifest = (exe.parent / "reference.json").read_bytes()
    build = json.loads(manifest)
    for file, record in build["files"].items():
        if record["sha256"].lower() != digest(exe.parent / file):
            raise RuntimeError(f"hash mismatch for {file}")
    if exe.name not in build["files"]:
        raise RuntimeError("rebuild with -Scenario before launching")
    exe, hashes = archive(exe, build)
    data = stage(args.data, args.staged)
    run_id = uuid.uuid4().hex
    run_dir = OUT / "runs" / ("host-" + run_id)
    profile = run_dir / "profile"
    if profile.resolve() != profile:
        raise RuntimeError("refusing a redirected profile")
    profile.mkdir(parents=True)
    (run_dir / "reference.json").write_bytes(manifest)
    # Some host readers explicitly reopen BASE_DATA_DIR ("./") to read base
    # records before a theme or mod overlay. Mirror their inputs here too.
    for tree in ("data", "lang", "items"):
        for asset in (CONTENT / tree).rglob("*"):
            if asset.is_file() and asset.suffix.lower() in (".json", ".txt"):
                dest = profile / asset.relative_to(CONTENT)
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(asset, dest)
    print(run_dir, flush=True)
    size = (1920, 1080) if args.full_hd else (1280, 720)
    environment = dict(os.environ, BARONY_HOST_1080P=str(int(args.full_hd)))
    metadata = dict(data, run=run_id, seed=args.seed, environment="host", resolution=size,
                    control="virtual-ds3-continuation" if args.resume_run else
                            "virtual-ds3-expedition" if args.expedition else
                            "virtual-ds3-journey" if args.journey else
                            "virtual-ds3-walk" if args.walk else "virtual-ds3-actions" if args.actions else
                            "virtual-ds3-quiet" if args.quiet else "virtual-ds3-split" if args.split else
                            "virtual-ds3-text" if args.pad_text else
                            "virtual-ds3" if args.pad else "keyboard",
                    exe_sha256=digest(exe), revision=build["revision"],
                    archive=exe.parent.relative_to(OUT).as_posix(), artifacts=hashes,
                    result="FAIL", phases={}, captures={})
    if args.walk or args.journey or args.resume_run:
        metadata["walk_step"] = args.walk_step
        metadata["walk_to"] = args.walk_to
        metadata["detour"] = args.detour
    if args.expedition:
        metadata["expedition_class"] = args.expedition_class
        metadata["pack"] = args.pack
        metadata["early_allies"] = args.allies or args.battle
        metadata["battle"] = args.battle
    report = run_dir / "result.json"
    try:
        states = {}
        if args.resume_run:
            prior, source = resume_arrival(args.resume_run, args.seed, args.walk_to, data["content_sha256"])
            saved = profile / "savegames" / source.name
            saved.parent.mkdir(exist_ok=True)
            expected_save = digest(source)
            shutil.copyfile(source, saved)
            if digest(saved) != expected_save or digest(source) != expected_save:
                raise RuntimeError("source save changed during copy")
            metadata.update(source_run=args.resume_run, source_sha256=expected_save, source_level=prior["level"])
        phases = ("reload",) if args.resume_run else ("new",) if args.journey else ("new", "reload")
        for phase in phases:
            navigating = args.resume_run or args.journey or (args.walk and phase == "reload")
            first = prior["level"] if args.resume_run else 0 if args.journey else 1
            identity = metadata["exe_sha256"]
            mode = (f" resume {first}" if args.resume_run else
                    f" expedition {args.expedition_class}" if args.expedition else
                    " journey" if args.journey else " walk" if args.walk else
                    " actions" if args.actions else " quiet" if args.quiet else " split" if args.split else
                    " padtext" if args.pad_text else " pad" if args.pad else "")
            if args.pack:
                mode += "-pack"
            elif args.allies:
                mode += "-allies"
            elif args.battle:
                mode += "-battle"
            if navigating:
                path = itinerary(first, args.walk_to, args.detour)
                if args.expedition or args.resume_run:
                    mode += f" {args.detour}"
                mode += f" {args.walk_step} {args.walk_to}"
            (profile / "reference.request").write_text(f"{run_id} {phase} {args.seed} {identity}{mode}\n")
            info = metadata["phases"][phase] = dict(result="FAIL")
            logs = profile / "log.txt"
            started = time.monotonic()
            try:
                result = subprocess.run([exe, "-windowed", "-nosound", f"-datadir={CONTENT}"],
                                        cwd=profile, timeout=args.timeout, env=environment)
                info["exit_code"] = result.returncode
            finally:
                info["duration_ms"] = round((time.monotonic() - started) * 1000)
                if logs.is_file():
                    logs.replace(run_dir / f"{phase}.log")
            result.check_returncode()
            text = (run_dir / f"{phase}.log").read_text(encoding="utf8", errors="replace")
            missing = re.search(r"(?im)^.*(?:unable to load language file|Error: Could not "
                                r"(?:open|locate) json file .*(?:/|\\)(?:data|items|lang)/).*$", text)
            if missing or "items.json hash verified successfully." not in text:
                raise RuntimeError(f"{phase}: incomplete required data load: "
                                   + (missing[0] if missing else "items.json hash mismatch"))
            info["required_data"] = "PASS"
            if "shutting down SDL and its subsystems..." not in text or "[PhysFS]: De-initializing..." not in text:
                raise RuntimeError(f"{phase}: missing shutdown evidence")
            info["shutdown"] = "PASS"
            events = [json.loads(line) for line in (profile / "events.jsonl").read_text().splitlines()]
            if any(e["run"] != run_id or e["build"] != identity or e["seed"] != args.seed or
                   e["scenario"] not in metadata["phases"] or e["result"] != "PASS" for e in events):
                raise RuntimeError(f"{phase}: stale or failed events, last was {events[-1:]}")
            observed = [e for e in events if e["scenario"] == phase]
            expected = ["start", "first_frame", "title", "menu", "lobby"]
            if args.split:
                expected += ["p1_login", "p2_login"]
            if navigating:
                expected += ["character", "start_map"] if args.journey else ["reload"]
                expected += check_walk(observed, args.walk_to, first, args.detour)
                if args.expedition:
                    check_expedition(observed, args.expedition_class)
                if args.pack:
                    check_pack(observed)
                    index = next(i for i, e in enumerate(observed)
                                 if e["milestone"] == "walk_start" and e["level"] == 5)
                    expected[index+1:index+1] = PACK_STAGES
                extra = []
                if args.battle:
                    check_battle(observed)
                    extra += BATTLE_STAGES
                if args.walk_to == 25:
                    check_boss(observed)
                    extra += BOSS_STAGES
                for index, e in enumerate(observed):
                    if e["milestone"] in extra:
                        expected.insert(index, e["milestone"])
                info["walk"] = [{key: event[key] for key in (
                    "level", "map_seed", "tiles_fnv1a", "hp", "tick", "doors", "replans",
                    "distance", "turns", "largest_step", "samples")}
                    for event in observed if event["milestone"] == "walk_floor"]
            elif phase == "new":
                if args.pad_text:
                    expected += ["pad_keyboard", "pad_cancel", "pad_name", "pad_seed"]
                expected += ["character", "start_map", "floor"]
                if args.split:
                    expected += ["p1_pick", "p2_pick"] + SPLIT_STAGES
                    check_split_picks([e for e in observed if e["milestone"].endswith("_pick")],
                                      next(e for e in observed if e["milestone"] == "floor"))
                else:
                    expected += ["movement"]
                    if args.pad:
                        expected += ["pause", "resume", "disconnect", "reconnect"]
                expected += ["inventory", "interaction", "save"]
            else:
                expected.append("reload")
                if args.quiet:
                    expected += ["quiet_begin", "quiet_end"]
                if args.actions:
                    action_order, ladders = check_actions(observed)
                    expected += action_order
                    info["ladder_descents"] = ladders
            expected.append("quit_request")
            if any((e["width"], e["height"]) != size for e in observed if e["milestone"] != "start"):
                raise RuntimeError(f"{phase}: expected a {size[0]}x{size[1]} window")
            if [e["milestone"] for e in observed] != expected:
                raise RuntimeError(f"{phase}: unexpected events {observed[-1:]}")
            if args.split:
                check_split(observed)
            elif args.pad:
                for event in observed:
                    label = event["milestone"]
                    if event.get("pad") != 1 or ("map_seed" in event and
                            event["assigned"] != int(label != "disconnect")):
                        raise RuntimeError(f"{phase}: unexpected controller assignment at {label}")
                    if label in ("pause", "resume", "disconnect", "reconnect") and (
                            event["paused"] != int(label in ("pause", "disconnect"))):
                        raise RuntimeError(f"{phase}: unexpected pause state at {label}")
            if any(not 0 < e["working_set_bytes"] <= e["peak_working_set_bytes"] or
                   e["private_bytes"] <= 0 for e in observed):
                raise RuntimeError(f"{phase}: invalid process memory counters")
            info["peak_working_set_bytes"] = max(e["peak_working_set_bytes"] for e in observed)
            info["max_sampled_private_bytes"] = max(e["private_bytes"] for e in observed)
            if args.journey:
                floor = dict(observed[expected.index("walk_floor")], milestone="floor")
            else:
                floor = observed[expected.index("floor" if phase == "new" else "reload")]
            info["baseline"] = "FAIL"
            if args.resume_run:
                for field in ("game_key", "map_seed", "level", "tiles_fnv1a", "hp", "class", "inventory", "equipped"):
                    if floor[field] != prior[field]:
                        raise RuntimeError(f"continuation mismatch in {field}")
                if digest(source) != expected_save:
                    raise RuntimeError("source save changed while replaying")
                info["baseline"] = "PASS"
            else:
                info["baseline"] = check_floor(floor, data["content_sha256"], text,
                                               args.expedition and args.expedition_class)
            states[phase] = floor if phase == "reload" else observed[-2]
            frames = (["menu", "character"] if args.journey else ["menu", "reload"] if phase == "reload"
                      else ["menu", "character", "floor", "inventory"])
            if args.walk_to == 25:
                frames += BOSS_STAGES
            if args.battle:
                frames += BATTLE_STAGES
            if args.pack:
                frames.append("pack_target")
            if phase == "new" and args.pad_text:
                frames.append("pad_keyboard")
            if phase == "new" and args.split:
                frames.append("p2_inventory")
            if phase == "reload" and args.quiet:
                info["quiet"] = check_quiet(observed)
                frames += ["quiet_begin", "quiet_end"]
            if navigating:
                for (level, secret), (after, track) in zip(path, path[1:]):
                    label = exit_label(level, secret, args.detour)
                    frames += [f"{label}-{'s' if secret else ''}{level}",
                               f"walk_floor-{'s' if track else ''}{after}"]
                if info["baseline"] == "PASS":
                    check_action_route(observed, args.seed, args.walk_to, first, args.detour)
            if phase == "reload" and args.actions:
                if info["baseline"] == "PASS":
                    check_action_route(observed, args.seed)
                frames += ["uid_item", "uid_door", "uid_npc", "action_npc"]
                frames += [f"uid_ladder-{level}" for level in range(1, ladders + 1)]
            for name in frames:
                frame = profile / f"{phase}-{name}.png"
                with frame.open("rb") as stream:
                    header = stream.read(24)
                if (header[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">II", header[16:]) != size):
                    raise RuntimeError(f"{frame.name}: invalid {size[1]}p capture")
                metadata["captures"][frame.name] = digest(frame)
            if len({metadata["captures"][f"{phase}-{name}.png"] for name in frames}) != len(frames):
                raise RuntimeError(f"{phase}: duplicate captures")
            info["result"] = "PASS"
        saved_fields = ["game_key", "map_seed", "level", "map_width", "map_height",
                        "tiles_fnv1a", "hp", "class", "inventory", "equipped"]
        if args.split:
            saved_fields += ["hp2", "class2", "inventory2", "equipped2", "camera0", "camera1"]
        if not args.journey and not args.resume_run:
            for field in saved_fields:
                if states["new"][field] != states["reload"][field]:
                    raise RuntimeError(f"cold reload differs in {field}: {states}")
        metadata["result"] = "PASS"
    except Exception as error:
        metadata["error"] = str(error)
        raise
    finally:
        report.write_text(json.dumps(metadata, indent=2))
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--data", type=Path, default=Path(os.environ.get("BARONY_DATA", "BaronyData")))
    parser.add_argument("--staged", action="store_true", help="reuse the previous private data copy")
    parser.add_argument("--configuration", choices=["Release", "RelWithDebInfo", "Debug"], default="Release")
    parser.add_argument("--seed", type=int, default=371970)
    parser.add_argument("--pad", action="store_true", help="exercise the DualShock 3 SDL bridge")
    parser.add_argument("--timeout", type=int, default=150, help="seconds per process")
    parser.add_argument("--1080p", dest="full_hd", action="store_true", help="use a 1920x1080 reference window")
    parser.add_argument("--walk-to", type=int, choices=range(3, 26), default=3,
                        help="stop on reaching this ordinary floor without additional reloads")
    parser.add_argument("--walk-step", type=int, choices=range(1, 6), default=1,
                        help="minimum elapsed simulation ticks between navigation decisions")
    parser.add_argument("--pack", action="store_true", help="toggle shield and eat bread on level five")
    parser.add_argument("--allies", action="store_true", help="summon Cleric followers on earlier floors")
    parser.add_argument("--battle", action="store_true", help="intercept nearby enemies and practice defending")
    parser.add_argument("--detour", type=int, default=0, help="take a secret exit on this regular floor")
    parser.add_argument("--expedition-class", choices=["cleric", "barbarian", "ninja", "wizard"], default="cleric")
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--pad-text", action="store_true", help="exercise the controller name and seed editor")
    variants.add_argument("--split", action="store_true", help="exercise two virtual DualShock controllers")
    variants.add_argument("--quiet", action="store_true", help="hold a cold reload still for 30 seconds")
    variants.add_argument("--resume-run", help="copy a verified journey autosave into a fresh replay profile")
    variants.add_argument("--expedition", action="store_true", help="new Cleric route with DS3 hotbar and healing")
    variants.add_argument("--journey", action="store_true", help="walk continuously from a new game's start map")
    variants.add_argument("--walk", action="store_true", help="walk to two normal exits with the virtual pad")
    variants.add_argument("--actions", action="store_true", help="aim at and interact with live dungeon entities")
    arguments = parser.parse_args()
    if arguments.expedition_class != "cleric" and not arguments.expedition:
        parser.error("--expedition-class requires --expedition")
    if arguments.detour and not (arguments.expedition or arguments.resume_run):
        parser.error("--detour requires --expedition or --resume-run")
    if arguments.walk_to == 25 and (not (arguments.expedition or arguments.resume_run) or arguments.detour):
        parser.error("Hamlet requires a regular expedition or verified regular autosave")
    if arguments.pack and (not arguments.expedition or arguments.expedition_class != "cleric" or
                           arguments.walk_to < 6 or arguments.detour):
        parser.error("--pack needs a regular Cleric expedition through level 6 or later")
    if arguments.allies and (not arguments.expedition or arguments.expedition_class != "cleric" or
                             arguments.walk_to <= 16 or arguments.detour or arguments.pack):
        parser.error("--allies needs a regular Cleric expedition past level 16 without --pack")
    if arguments.battle and (not arguments.expedition or arguments.expedition_class != "cleric" or
                             arguments.detour or arguments.pack or arguments.allies):
        parser.error("--battle needs a regular Cleric expedition without other variants")
    arguments.journey |= arguments.expedition
    if (arguments.walk_step != 1 or arguments.walk_to != 3) and not (arguments.walk or arguments.journey or arguments.resume_run):
        parser.error("--walk-step and --walk-to require --walk, --journey, --expedition or --resume-run")
    arguments.pad |= (arguments.pad_text or arguments.split or arguments.quiet or arguments.actions or
                      arguments.walk or arguments.journey or bool(arguments.resume_run))
    run(arguments)
