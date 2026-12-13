"""Check the Debug Newlib heap samples in one archived DEX run."""
import argparse
import json
from pathlib import Path
import re
from statistics import median


STAGES = ("memory", "settings", "mounts", "engine", "game", "menuMemory", "progress")
COUNTERS = ("arena", "live", "free", "chunks", "top")


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def collect(lines, identity):
    run = identity["run"]
    require(re.fullmatch("[0-9a-f]{16}", run), "invalid run ID")
    points, cycles = [], []
    pending = previous = None
    for number, line in enumerate(lines, 1):
        if line.startswith("BNY "):
            require(not pending, f"missing heap record before line {number}")
            row = json.loads(line[4:])
            require(all(row[k] == identity[k] for k in ("run", "build", "scenario", "seed")),
                    f"wrong run identity on line {number}")
            memory = re.match(r"available=(\d+) ", row["detail"])
            if memory and row["stage"] in STAGES:
                require(row["result"] == "PASS", f"memory query failed on line {number}")
                pending = dict(stage=row["stage"], tick=row["tick"], available=int(memory[1]))
                if previous and previous["stage"] == "soak_ready":
                    index = re.search(r"\bcy=(\d+) ", previous["detail"])
                    require(index and int(index[1]) == len(cycles) and previous["tick"] == row["tick"]
                            and row["stage"] == "progress", f"wrong soak checkpoint at line {number}")
                    pending["cycle"] = len(cycles) + 1
            previous = row
        elif line.startswith("BNY_HEAP"):
            fields = line.split()
            require(pending and len(fields) == 11 and fields[:4] == ["BNY_HEAP", "1", run, pending["stage"]],
                    f"unexpected heap record on line {number}")
            require(all(re.fullmatch(r"[0-9]{1,10}", f) for f in fields[4:]),
                    f"malformed heap counters on line {number}")
            tick, available, arena, live, free, chunks, top = map(int, fields[4:])
            require((tick, available) == (pending["tick"], pending["available"]) and
                    tick < 2**32 and available <= 256 << 20, f"stale heap record on line {number}")
            require(live + free == arena <= 256 << 20 and top <= free and chunks <= free + 1,
                    f"inconsistent allocator counters on line {number}")
            pending.update(line=number, arena=arena, live=live, free=free, chunks=chunks, top=top,
                           free_below_top=free - top)
            points.append(pending)
            if "cycle" in pending:
                cycles.append(pending)
            pending = None
    require(points and not pending, "missing heap samples")
    require(len(cycles) == {"soak": 12, "soaksmoke": 2}.get(identity["scenario"], 0),
            "missing soak memory checkpoints")
    return points, cycles


def analyze(lines, identity):
    points, cycles = collect(lines, identity)
    keys = COUNTERS + ("free_below_top", "available")
    report = {k: identity[k] for k in ("run", "build", "scenario", "seed")}
    report.update(samples=len(points), peak={k: max(p[k] for p in points) for k in keys[:-1]},
                  minimum_xdr_available=min(p["available"] for p in points))
    if cycles:
        report["soak_checkpoints"] = cycles
    if len(cycles) == 12:
        # Positive values mean more bytes/chunks in the final three cycles.
        # The available counter falls as total system memory usage rises.
        report["warm_delta"] = {
            k: median(p[k] for p in cycles[-3:]) - median(p[k] for p in cycles[2:5]) for k in keys
        }
    report["points"] = points
    return report


def report(folder):
    info = json.loads((folder / "build.json").read_text(encoding="utf-8-sig"))
    with (folder / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        return analyze(log, info)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    print(json.dumps(report(args.folder), indent=2))
