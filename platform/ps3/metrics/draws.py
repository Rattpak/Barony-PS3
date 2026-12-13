"""Match bounded renderer samples to validated DEX frame telemetry."""

import argparse
import json
from collections import defaultdict
from pathlib import Path
from statistics import median

from summary import decode, require

PASSES = {"w": "world", "v": "voxel", "s": "sprite", "ui": "other", "pick": "selection"}
WIDTHS = dict(f=1, t=1, menu=1, **{name: 3 for name in PASSES},
              model=2, light=3, peak=1, factor=1, cache=5, fifo=3, culled=2)


def fields(line):
    require(len(line) <= 512, "oversized draw record")
    row = {}
    for field in line.split()[1:]:
        name, _, value = field.partition("=")
        parts = value.split(",")
        require(name in WIDTHS and name not in row and len(parts) == WIDTHS[name],
                f"invalid draw field {name!r}")
        require(all(p.isascii() and p.isdigit() and int(p) < 2**32 for p in parts),
                f"invalid draw counter {name!r}")
        row[name] = tuple(map(int, parts)) if len(parts) > 1 else int(value)
    require(row.keys() | {"cache", "fifo", "culled"} == WIDTHS.keys() and row["menu"] in (0, 1),
            "incomplete draw record")
    if "culled" in row:
        calls, vertices = row["culled"]
        require("fifo" in row and bool(calls) == bool(vertices) and vertices % 6 == 0
                and vertices >= 6 * calls, "invalid culled voxel counts")
    if "fifo" in row:
        _, wraps, wait = row["fifo"]
        require("cache" in row and (wraps or not wait), "invalid command queue counts")
    if "cache" in row:
        hits, misses, uploaded, used, _ = row["cache"]
        require(hits + misses <= row["v"][0] and used <= 16*1024**2 and
                used % 32 == uploaded % 32 == 0, "invalid mesh cache counts")
    return row


def summarize(rows):
    def timing(values):
        return dict(median_ms=median(values)/1000, max_ms=max(values)/1000)
    report = dict(samples=len(rows), first=rows[0]["f"], last=rows[-1]["f"],
                  frame=timing([r["dt"] for r in rows]), passes={})
    for key, name in PASSES.items():
        values = [r[key] for r in rows]
        report["passes"][name] = dict(timing([v[2] for v in values]),
                                      calls=sum(v[0] for v in values),
                                      vertices=sum(v[1] for v in values))
    if "cache" in rows[0]:
        counters = [r["cache"] for r in rows]
        hits, misses, uploaded, _, wraps = map(sum, zip(*counters))
        report["cache"] = dict(hits=hits, misses=misses, uploaded_bytes=uploaded,
                               hit_fraction=hits/(hits+misses) if hits+misses else None,
                               peak_used_bytes=max(c[3] for c in counters), wraps=wraps)
    if "fifo" in rows[0]:
        kicks, wraps, waits = zip(*(r["fifo"] for r in rows))
        report["fifo"] = dict(kicks=sum(kicks), wraps=sum(wraps), wait=timing(waits))
    if "culled" in rows[0]:
        calls, vertices = zip(*(r["culled"] for r in rows))
        report["culled_voxels"] = dict(calls=sum(calls), vertices=sum(vertices))
    report["light"] = dict(peak=max(r["peak"] for r in rows)/1000,
                           final_camera_rgb=[v/1000 for v in rows[-1]["light"]],
                           final_multiplier=rows[-1]["factor"]/1000)
    return report


def match(lines, samples):
    groups = defaultdict(list)
    last = count = 0
    cached = None
    for line in lines:
        if not line.startswith("BNY_DRAW "):
            continue
        r = fields(line)
        count += 1
        require(count <= 512 and last < r["f"] <= len(samples), "invalid draw sample ordering")
        last = r["f"]
        frame = samples[last-1]
        require(r["t"] == frame.tick, f"tick differs at frame {last}")
        version = ("cache" in r, "fifo" in r, "culled" in r)
        require(cached is None or cached == version, "mixed draw record versions")
        cached = version
        r["dt"] = frame.dt
        groups[frame.phase].append(r)
    require(groups, "missing draw samples")
    return {phase: summarize(rows) for phase, rows in groups.items()}


def report(directory):
    identity = json.loads((directory / "build.json").read_text(encoding="utf-8-sig"))
    require(identity["configuration"] == "Debug" and identity["run"] == directory.name,
            "directory or configuration mismatch")
    with (directory / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        header, frames, _ = decode(log, identity)
        log.seek(0)
        return dict(identity=header, sampled_phases=match(log, frames))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    try:
        print(json.dumps(report(parser.parse_args().directory), indent=2))
    except (OSError, ValueError, KeyError, TypeError) as err:
        raise SystemExit(f"draw report invalid  {err}") from None
