"""Correlate sampled DEX UID query costs with directed action/split events."""

import argparse
import json
from pathlib import Path
import re

PICK = re.compile(r"BNY_PICK n=(\d+) t=(\d+) view=(\d+),(\d+),(\d+),(\d+) "
                  r"at=(\d+),(\d+) uid=(\d+) error=(\d+) us=(\d+) "
                  r"calls=(\d+) vertices=(\d+) rejected=(\d+)", re.ASCII)
READ = re.compile(r"gpu split uid views=2 pixels=16384 readUs=(\d+) waitUs=(\d+) pass", re.ASCII)
STAGES = {"actions": ["uid_item", "uid_door", "uid_ladder", "uid_ladder", "uid_npc"],
          "split": ["p1_pick", "p2_pick"], "gpu": ["gpu"]}


def require(condition, error):
    if not condition:
        raise ValueError(error)


def query(line):
    match = PICK.fullmatch(line)
    require(match and len(line) < 256, "malformed UID timing")
    fields = list(map(int, match.groups()))
    require(max(fields) < 2**32, "UID counter overflow")
    n, tick, x, y, w, h, px, py, uid, error, us, calls, vertices, rejected = fields
    require(not error and x <= px < x+w and y <= py < y+h, "invalid sample or viewport")
    require(n and rejected <= vertices, "invalid query counters")
    return dict(n=n, tick=tick, view=[x, y, w, h], at=[px, py], uid=uid, us=us,
                calls=calls, vertices=vertices, rejected=rejected)


def stats(samples):
    times = sorted(s["us"] for s in samples)

    def percentile(p):
        q, r = divmod(p * (len(times)-1), 100)
        return (times[q]*(100-r) + times[min(q+1, len(times)-1)]*r) / 100

    return dict(count=len(times), mean_us=sum(times)/len(times), p50_us=percentile(50),
                p95_us=percentile(95), p99_us=percentile(99), max_us=times[-1],
                candidates=sum(s["vertices"] for s in samples),
                rejected=sum(s["rejected"] for s in samples))


def match(lines, meta):
    scenario = meta["scenario"]
    require(scenario in STAGES and meta["configuration"] == "Debug", "unsupported build or scenario")
    samples, matched, cameras = [], [], []
    previous = 0
    read = None
    shutdown = False
    for line in lines:
        line = line.rstrip("\r\n")
        if line.startswith("BNY_PICK "):
            s = query(line)
            require(scenario != "gpu" and len(samples) < 128 and s["n"] > previous,
                    "unexpected, duplicate or out-of-order query")
            previous = s["n"]
            samples.append(s)
        elif line.startswith("gpu split uid "):
            found = READ.fullmatch(line)
            require(scenario == "gpu" and found and read is None, "invalid RSX UID check")
            read = dict(pixels=16384, views=2, read_us=int(found[1]), wait_us=int(found[2]))
        elif line.startswith("BNY {"):
            row = json.loads(line[4:])
            require(all(row[k] == meta[k] for k in ("run", "build", "scenario", "seed")),
                    "mixed run identities")
            name = row["stage"]
            require(row["result"] == "PASS", f"failed stage {name}")
            if name == "shutdown":
                shutdown = True
            if name == "gpu" and scenario == "gpu":
                require(read, "GPU trace has no split UID check")
                matched.append(dict(stage=name))
                continue
            detail = dict(t.split("=", 1) for t in row["detail"].split() if "=" in t)
            if scenario == "split" and name == "floor":
                cameras = [list(map(int, detail[f"cam{i}"].split(","))) for i in range(2)]
            if name == "progress":
                name = detail.get("event")
            if name not in STAGES[scenario]:
                continue
            require(samples, "no preceding BNY_PICK timing")
            s = samples[-1]
            x, y, w, h = s["view"]
            require(s["tick"] == row["tick"] and s["uid"] == int(detail["pixel"]) != 0,
                    f"no matching raw UID at {name}")
            require(s["at"] == [x+w//2, y+h//2], f"off-center query at {name}")
            target = int(detail["target"])
            require(target == int(detail["resolved"]) != 0, f"wrong resolved UID at {name}")
            if scenario == "split":
                i = len(matched)
                require(len(cameras) == 2 and i < 2 and int(detail["player"]) == i and
                        int(detail["directed"]) == 1 and cameras[i] == s["view"] and
                        [int(detail["px"]), int(detail["py"])] == s["at"], "wrong player viewport")
            else:
                require(x == y == 0 and int(detail["tooltip"]) == target, "wrong action target")
            matched.append(dict(stage=name, target=target, **s))

    require(shutdown, "missing shutdown")
    require([s["stage"] for s in matched] == STAGES[scenario], "incomplete directed UID trace")
    result = dict(run=meta["run"], scenario=scenario, build=meta["build"], seed=meta["seed"])
    if scenario == "gpu":
        return dict(result, rsx_reference=read)
    if scenario == "split":
        for key in ("target", "uid", "at", "view"):
            require(matched[0][key] != matched[1][key], f"duplicate split {key}")
    return dict(result, sampled_cpu_queries=stats(samples), directed=matched)


def report(folder):
    meta = json.loads((folder / "build.json").read_text(encoding="utf-8-sig"))
    require(meta["run"] == folder.name, "run directory mismatch")
    with (folder / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        return match(log, meta)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    try:
        print(json.dumps(report(parser.parse_args().folder), indent=2))
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise SystemExit(f"Picking data invalid  {exc}") from None
