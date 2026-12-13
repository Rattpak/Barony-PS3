"""Cross-check a recorded Memory tab session against its PS3 replay and two journals."""
import argparse
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "devtool"))
from bridge import POOLS


def require(condition, error):
    if not condition:
        raise ValueError(error)


def check(folder):
    replay = json.loads((folder / "bar-results.json").read_bytes())
    require(replay["run"] == folder.name, "Wrong replay identity")
    rows = [json.loads(s) for s in (folder / "pools-telemetry.jsonl").read_bytes().splitlines()]
    require(rows and len({r["stats"]["session"] for r in rows}) == 1, "Expected one session")
    require(all(r["stats"]["build"] == "development" for r in rows), "Unexpected release telemetry")
    require(all(not r["pools"] for r in rows if r["stats"]["state"] in ("loading", "starting")),
            "Counters sampled while loading")
    log = (folder / "devtool.log").read_text(encoding="utf-8")
    session = rows[0]["stats"]["session"]
    require(f"Session {session} started" in log, "Different log session")
    log = log.split(f"Session {session} started", 1)[1].split("SYSTEM  Session ", 1)[0]
    for save in replay["saves"]:
        level = save["level"]
        group = [r for r in rows if r["stats"]["level"] == level and r["stats"]["state"] == "playing"]
        require(len(group) >= 3, "Missing floor samples")
        require(any("Pools ·" in line and f"level {level} ·" in line for line in log.splitlines()),
                "Missing floor breakdown")
        first = {p["id"]: p["bytes"] for p in group[0]["pools"]}
        entities = []
        for r in group:
            s = r["stats"]
            require(s["seed"] == save["seed"], "Different map")
            pools = {p["id"]: p for p in r["pools"]}
            require(pools.keys() == POOLS.keys(), "Incomplete rows")
            for space, total in (("XDR", s["xdr_total"] - s["xdr_free"]), ("RSX", s["textures"])):
                require(sum(p["bytes"] for p in pools.values() if p["space"] == space) == total,
                        f"Inconsistent {space} total")
            for key, p in pools.items():
                require(p["peak"] >= p["bytes"] and p["delta"] == p["bytes"] - first[key],
                        f"Bad peak or floor delta for {key}")
            entities.append(pools["entities"]["bytes"])
        require(all(first[k] > 0 for k in ("map", "voxels", "audio", "entities", "stats")),
                "Missing gameplay payloads")
        require(first["saves"] == 0, "Expected a file-backed development replay")
        print(f"Level {level}, {len(group)} samples, {len(first)} rows, "
              f"entity bytes {min(entities)} to {max(entities)}")
    tty = (folder / "tty.log").read_text(errors="replace")
    timings = re.findall(r"^BNY_POOLS samples=(\d+) total_us=(\d+) max_us=(\d+)", tty, re.MULTILINE)
    require(len(timings) == 1, "Expected a single pool timing record")
    n, total, worst = map(int, timings[0])
    require(n and worst <= total <= n * worst, "Invalid pool timing")
    print(f"PASS {n} samples, mean {total/n:.2f} us, max {worst} us, "
          f"telemetry drops {max(r['stats']['drops'] for r in rows)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    check(parser.parse_args().folder)
