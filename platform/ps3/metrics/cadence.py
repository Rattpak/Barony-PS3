"""Measure completed GCM flips inside contiguous phases of one saved DEX run."""
import argparse
from collections import Counter, defaultdict
from itertools import pairwise
import json
from pathlib import Path
import re
from typing import NamedTuple

from summary import decode, ratio, require


class Marker(NamedTuple):
    frame: int
    tick: int
    sent: int
    done: int
    stamp: int
    blank: int
    single: int
    double: int
    longer: int
    invalid: int
    age: int
    wait: int
    wraps: int
    fifo: int


RECORD = re.compile(
    r"BNY_FLIP f=(\d+) t=(\d+) sent=(\d+) done=(\d+) stamp=(-?\d+) blank=(\d+) "
    r"cadence=(\d+),(\d+),(\d+),(\d+) age=(\d+) wait=(\d+) wraps=(\d+) fifo=(\d+)", re.ASCII)


def markers(lines, samples):
    records, drained = [], None
    for raw in lines:
        if not raw.startswith("BNY_FLIP "):
            continue
        line = raw.strip()
        if line == "BNY_FLIP overlap=1":
            continue
        require(line != "BNY_FLIP overlap=0", "overlap was disabled, no GCM timestamps")
        require(drained is None and len(line) < 320, "late or oversized flip record")
        end = re.fullmatch(r"BNY_FLIP drained=([0-9]+) completed=([0-9]+)", line)
        if end:
            require(end[1] == end[2], "undrained frame")
            drained = int(end[1])
            continue
        match = RECORD.fullmatch(line)
        require(match, "malformed flip record")
        r = Marker(*map(int, match.groups()))
        require(1 <= r.frame <= len(samples) and samples[r.frame-1].tick == r.tick,
                f"frame {r.frame} does not match telemetry")
        require(r.sent == r.done + 1 and sum(r[6:10]) == max(0, r.done-1),
                f"inconsistent flip totals at {r.frame}")
        if records:
            prev = records[-1]
            require(r.frame > prev.frame and r.done-prev.done >= r.frame-prev.frame
                    and all(a <= b for a, b in zip(prev[6:], r[6:])),
                    f"flip counter regression at {r.frame}")
        records.append(r)
    require(records, "missing BNY_FLIP telemetry")
    require(drained is not None and drained >= records[-1].sent, "missing final flip drain")
    return records, drained


def phases(samples, events, scenario):
    # Follow route.py's open start and inclusive ladder tick. Give each leg
    # a separate identity, even on adjacent secret and regular floors.
    legs = []
    if scenario in ("walk", "journey", "detour", "citadel", "battle", "survival", "nativedeath"):
        route = [e for e in events if e["stage"] in ("walk_start", "walk_ladder", "walk_portal")]
        require(route and len(route) % 2 == 0, "incomplete route")
        for start, end in zip(route[::2], route[1::2]):
            require(start["stage"] == "walk_start" and end["stage"] != "walk_start"
                    and start["tick"] < end["tick"], "bad route boundaries")
            legs.append((start["tick"], end["tick"]))
    resets = [s.frame for s in samples if s.tick_delta is None]
    start = resets[0] if resets else 1
    stop = resets[1] if len(resets) > 1 else len(samples)+1
    fight = [e["tick"] for e in events if e["stage"] in ("survival_ready", "survival_death")]
    leg = 0
    for s in samples:
        label = (s.phase, 0)
        if legs and start <= s.frame < stop and s.phase == "active":
            while leg < len(legs) and s.tick > legs[leg][1]:
                leg += 1
            if leg < len(legs) and legs[leg][0] < s.tick:
                label = ("travel", leg+1)
            elif len(fight) == 2 and fight[0] < s.tick <= fight[1]:
                label = ("encounter", 0)
        yield label


def summarize(spans):
    counts = Counter()
    for a, b in spans:
        counts.update({field: getattr(b, field)-getattr(a, field) for field in Marker._fields[3:]})
    n = counts["done"]
    return dict(completed=n, elapsed_us=counts["stamp"], fps=ratio(n, counts["stamp"]),
                vblanks=counts["blank"], single=counts["single"], double=counts["double"],
                longer=counts["longer"], invalid=counts["invalid"], wraps=counts["wraps"],
                observed_us_per_flip=round(counts["age"]/n, 2),
                blocked_us_per_flip=round(counts["wait"]/n, 2),
                fifo_us_per_flip=round(counts["fifo"]/n, 2))


def analyze(records, samples, labels, phase=None, windows=False):
    totals, groups, excluded = defaultdict(list), [], Counter()
    for a, b in pairwise(records):
        # Marker f was printed immediately after submitting f. Its hardware
        # timestamp belongs to f-1. Both stamps and both logged markers must
        # be in the same phase, including all intervening submissions.
        label = labels[a.frame-1]
        if (a.frame < 2 or label[0] == "capture"
                or any(item != label for item in labels[a.frame-2:b.frame])
                or any(s.tick_delta is None for s in samples[a.frame-1:b.frame])):
            excluded["boundary_or_capture"] += 1
        elif b.frame-a.frame > 60 or b.done-a.done != b.frame-a.frame:
            excluded["gap_or_extra_flip"] += 1
        elif a.stamp <= 0 or b.stamp <= a.stamp or b.blank < a.blank:
            excluded["invalid_clock"] += 1
        elif phase is None or label[0] == phase:
            totals[label[0]].append((a, b))
            if windows or not groups or groups[-1][-1][1] != a:
                groups.append([])
            groups[-1].append((a, b))
    require(groups, f"no complete in-phase intervals for {phase or 'this run'}")
    sections = []
    for group in groups:
        a, b = group[0][0], group[-1][1]
        name, leg = labels[a.frame-1]
        sections.append(dict(phase=name, leg=leg or None, markers=[a.frame, b.frame],
                             ticks=[a.tick, b.tick], **summarize(group)))
    return dict(phases={name: summarize(spans) for name, spans in totals.items()},
                excluded_pairs=dict(excluded), sections=sections)


def measure(path, phase=None, windows=False):
    identity = json.loads((path / "build.json").read_bytes())
    require(identity["run"] == path.name, "wrong run directory")
    with (path / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        header, samples, dropped = decode(log, identity)
        require(dropped == 0, "missing frame telemetry")
        log.seek(0)
        records, drained = markers(log, samples)
        log.seek(0)
        events = [json.loads(line[4:]) for line in log if line.startswith("BNY {")]
    require(all(all(e[k] == header[k] for k in ("run", "build", "scenario", "seed"))
                for e in events), "mismatched scenario events")
    labels = list(phases(samples, events, header["scenario"]))
    return dict(identity=header, drained=drained, **analyze(records, samples, labels, phase, windows))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--phase", help="only this phase, for example quiet or travel")
    parser.add_argument("--windows", action="store_true", help="show individual marker intervals")
    args = parser.parse_args()
    try:
        print(json.dumps(measure(args.run, args.phase, args.windows), indent=2))
    except (OSError, ValueError, KeyError) as error:
        parser.error(str(error))
