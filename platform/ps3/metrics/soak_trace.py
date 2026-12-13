"""Break down simulation counters in a completed DEX gameplay soak."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re

from summary import decode, require, stats


# The game omits cumulative counters inside Walk. Keep everything from
# the end of movement to the next pause as one interval, including captures.
STAGE = {"first_frame": "startup", "title": "startup", "menu": "selection",
         "lobby": "selection", "character": "selection", "start_map": "start_map",
         "soak_inventory": "input", "soak_closed": "input", "soak_pause": "input",
         "soak_resume": "input", "soak_sample": "movement", "soak_ready": "movement",
         "soak_leave": "navigation_exit", "reload": "continue", "quit_request": "quit"}


def account(header, frames, events, soak):
    count, samples = {"soak": (12, 10), "soaksmoke": (2, 3)}[header["scenario"]]
    menu = ["menu", "lobby"]
    route = menu + ["character", "start_map", "soak_inventory", "soak_closed", "soak_pause",
                    "soak_resume"] + ["soak_sample"] * samples + ["soak_ready", "soak_leave"]
    expected = ["first_frame", "title"] + route * count + menu + ["reload", "quit_request"]
    executed, discarded, capture_us = Counter(), Counter(), Counter()
    movement, cycles = [], []
    previous = None
    old_frame = old_ran = old_lost = pos = 0
    for event in events:
        require(all(event[k] == header[k] for k in ("run", "build", "scenario", "seed"))
                and event["result"] == "PASS", "stale or failed event")
        detail = event["detail"]
        name = event["stage"]
        if name == "progress" and "event=soak_sample" in detail.split():
            name = "soak_sample"
        if name not in STAGE:
            continue
        require(pos < len(expected) and name == expected[pos], f"unexpected checkpoint {name}")
        fields = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)(?= |$)", detail)}
        require(all(k in fields for k in ("fr", "ran", "lost")), f"missing counters at {name}")
        frame, ran, lost = fields["fr"], fields["ran"], fields["lost"]
        require(old_frame <= frame <= len(frames) and frame and ran >= old_ran and lost >= old_lost,
                f"regressing counters at {name}")
        require(frames[frame - 1].tick == event["tick"], f"wrong tick at {name}")
        section = "return" if name == "menu" and previous == "soak_leave" else STAGE[name]
        executed[section] += ran - old_ran
        discarded[section] += lost - old_lost
        for sample in frames[old_frame:frame]:
            if sample.phase == "capture":
                capture_us[section] += sample.dt
        if name == "soak_resume":
            start, started, dropped = frame, ran, lost
        elif name == "soak_ready":
            segment = frames[start:frame]
            require(fields["cy"] == len(cycles) and segment and
                    all(s.tick_delta is not None and s.phase == "active" for s in segment) and
                    sum(s.tick_delta for s in segment) == ran - started, "invalid movement segment")
            result = stats(segment, header)
            cycles.append(dict(cycle=fields["cy"] + 1, active_ms=fields["active"], legs=fields["legs"],
                               distance=fields["dist10"] / 10, executed=ran - started,
                               discarded=lost - dropped, tps=result["ticks_per_second"],
                               frames=len(segment), frame_ms=result["frame_ms"]))
            movement.extend(segment)
        previous, old_frame, old_ran, old_lost = name, frame, ran, lost
        pos += 1
    require(movement, "no movement frames")
    timing = soak["timing"]
    elapsed_us = sum(s.dt for s in movement)
    require(pos == len(expected) and len(frames) == soak["frame_count"] == old_frame and
            len(cycles) == soak["cycles"] and sum(c["active_ms"] for c in cycles) == soak["active_ms"] and
            sum(c["legs"] for c in cycles) == soak["corridor_legs"] and
            round(sum(c["distance"] for c in cycles), 1) == soak["distance"] and
            round(1e6 * executed["movement"] / elapsed_us, 3) == timing["movement_tps"] and
            sum(executed.values()) == timing["executed"] and sum(discarded.values()) == timing["discarded"] and
            executed["movement"] == timing["movement_ticks"] and discarded["movement"] == timing["movement_discarded"],
            "incomplete or inconsistent soak evidence")
    return dict(identity=header, executed=executed, discarded=discarded, capture_us=capture_us,
                intervals=cycles, movement=stats(movement, header))


def report(folder):
    def read(name):
        return json.loads((folder / name).read_text(encoding="utf-8-sig"))

    identity, assessment = read("build.json"), read("assessment.json")
    require(assessment["status"] == "PASS" and assessment["environment"] == "DEX" and
            all(identity[k] == assessment[k] for k in ("run", "build", "scenario")), "failed or wrong archive")
    with (folder / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        header, frames, dropped = decode(log, identity)
        log.seek(0)
        events = [json.loads(line[4:]) for line in log if line.startswith("BNY ")]
    require(events == assessment["events"] and not dropped and all(not f.failures for f in frames),
            "changed milestones, dropped frames or GPU failure")
    return account(header, frames, events, read("soak.json"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    print(json.dumps(report(args.folder), indent=2))
