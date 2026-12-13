"""Summarize per-process memory, movement and saves in a Windows soak archive."""
import argparse
import hashlib
import json
import re
from statistics import median

if __package__:
    from .check_soak import LIMITS, check_folder, require
    from .test import BASE_FLOORS, OUT
else:
    from check_soak import LIMITS, check_folder, require
    from test import BASE_FLOORS, OUT


def stats(samples):
    return dict(low=min(samples), median=median(samples), high=max(samples),
                first=samples[0], last=samples[-1], change=samples[-1] - samples[0])


def summarize(events, profile, info, evidence=None):
    count, duration, period = LIMITS[info["scenario"]]
    active = legs = crossings = distance = steps = slots = size = 0
    samples, rows, endpoints, resident, fingerprints = [], [], [], [], []
    for event in events:
        require(event["result"] == "PASS" and event["run"] == info["run"] and
                event["seed"] == info["seed"] and event["build"] == info["build"],
                "failed event or different run")
        stage = event["milestone"]
        if stage == "walk_floor":
            require(len(rows) == crossings + 1 and event["descents"] == 1 and event["level"] == 1,
                    "unexpected floor transition")
            crossings += 1
            continue
        if stage not in ("soak_sample", "soak_ready", "soak_save"):
            continue
        event.update({k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", event.get("soak", ""))})
        require(event["cy"] == event["slot"] == slots < count, "unexpected cycle or slot")
        if stage == "soak_sample":
            require(len(rows) == slots and event["private_bytes"] > 0 and
                    event["working_set_bytes"] > 0, "missing active memory")
            require((len(samples) + 1) * period <= event["active"] <
                    (len(samples) + 1) * period + 251, "missing interval")
            samples.append(event)
        elif stage == "soak_ready":
            require(len(rows) == slots and len(samples) == duration // period and
                    all(event[k] == samples[-1][k] for k in ("active", "nm", "legs", "dist10")),
                    "movement counters disagree")
            require(event["private_bytes"] > 0 and event["working_set_bytes"] > 0, "missing checkpoint")
            endpoints.append(event["private_bytes"])
            resident.append(event["working_set_bytes"])
            active += event["active"]
            legs += event["legs"]
            distance += event["dist10"]
            steps += event["nm"]
            rows.append(dict(cycle=len(endpoints), active_ms=active, legs=legs, distance=distance / 10,
                             movement_samples=steps, gap_ms=event["gap"], private_bytes=endpoints[-1],
                             working_set_bytes=resident[-1],
                             rolling_private_median=median(endpoints[-3:]) if len(endpoints) >= 3 else None,
                             rolling_resident_median=median(resident[-3:]) if len(resident) >= 3 else None,
                             active_private=stats([s["private_bytes"] for s in samples]),
                             active_working_set=stats([s["working_set_bytes"] for s in samples])))
            samples.clear()
        else:
            require(len(rows) == crossings == slots + 1 and event["level"] == 1 and
                    (event["map_seed"], event["tiles_fnv1a"]) == BASE_FLOORS[info["seed"]],
                    "missing movement or wrong floor")
            payload = (profile / "savegames" / f"savegame{slots}.baronysave").read_bytes()
            saved = json.loads(payload)
            require(saved["gamekey"] == info["seed"] and saved["magic_cookie"] == "BARONYJSONSAVE" and
                    saved["game_version"] == 502 and saved["dungeon_lvl"] == 1 and
                    saved["mapseed"] == event["map_seed"] and saved["players"][0]["stats"]["HP"] == event["hp"],
                    "wrong slot contents")
            size += len(payload)
            fingerprints.append(hashlib.sha256(payload).hexdigest())
            rows[-1].update(slot=slots, slot_bytes=len(payload), slot_sha256=fingerprints[-1],
                            slots=slots + 1, total_slot_bytes=size)
            slots += 1
    result = dict(run=info["run"], status="INCOMPLETE", movement_intervals=rows,
                  active_ms=active, legs=legs, distance=distance / 10, movement_samples=steps,
                  transitions=crossings, slots=slots, total_slot_bytes=size)
    if samples:
        result["ongoing"] = dict(cycle=slots + 1, active_ms=samples[-1]["active"],
                                 legs=samples[-1]["legs"], distance=samples[-1]["dist10"] / 10,
                                 active_private=stats([s["private_bytes"] for s in samples]))
    if evidence is not None:
        require(not samples and slots == count and active == evidence["active_ms"] and
                legs == evidence["corridor_legs"] and distance / 10 == evidence["distance"] and
                endpoints == evidence["memory"] and fingerprints == evidence["slots"],
                "report does not match verified movement and saves")
        if info["scenario"] == "soak":
            drift = median(endpoints[-3:]) - median(endpoints[2:5])
            require(drift == evidence["warm_growth_bytes"], "different warm memory growth")
            result["warm_growth_bytes"] = drift
            result["warm_working_set_growth_bytes"] = median(resident[-3:]) - median(resident[2:5])
            result["warm_active_change_median"] = median(row["active_private"]["change"] for row in rows[2:])
            result["warm_working_set_change_median"] = median(row["active_working_set"]["change"] for row in rows[2:])
        result["status"] = "VERIFIED"
    return result


def report(run, live=False):
    require(re.fullmatch(r"[0-9a-f]{32}", run), "invalid ID")
    folder = OUT / "runs" / ("host-" + run)
    profile = folder / "profile"
    identity, mode, seed, build, scenario = (profile / "reference.request").read_text().split()
    original = json.loads((folder / "reference.json").read_text())
    require(identity == run and mode == "new" and scenario in LIMITS and
            build == original["files"]["barony_scenario.exe"]["sha256"].lower(), "wrong identity")
    info = dict(run=run, scenario=scenario, seed=int(seed), build=build)
    evidence = None
    if not live or (folder / "result.json").exists():
        archive = json.loads((folder / "result.json").read_text())
        require(archive["result"] == "PASS" and archive["exit_code"] == 0 and
                all(archive[k] == v for k, v in info.items()), "failed or wrong archive")
        evidence, _ = check_folder(folder, archive)
    # Ignore only a partial line at the end of an actively written log.
    raw = (profile / "events.jsonl").read_bytes()
    if evidence is None:
        raw = raw.rpartition(b"\n")[0]
    return summarize([json.loads(line) for line in raw.splitlines()], profile, info, evidence)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run")
    parser.add_argument("--live", action="store_true", help="permit incomplete diagnostic data")
    args = parser.parse_args()
    print(json.dumps(report(args.run, args.live), indent=2))
