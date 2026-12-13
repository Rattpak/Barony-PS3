"""Measure the first death frame and camera without the later cold slot probes."""
import argparse
import json
import re
from pathlib import Path

from summary import decode, require, stats


def measure(folder):
    identity = json.loads((folder / "build.json").read_bytes())
    require(identity["run"] == folder.name and identity["scenario"] == "nativedeath"
            and identity["nativeOrigin"] == folder.name and identity["configuration"] == "Debug",
            "expected a fresh native death run")
    lines = (folder / "tty.log").read_text(encoding="utf-8-sig", errors="replace").splitlines()
    header, samples, dropped = decode(lines, identity)
    require(not dropped, "incomplete frame data")
    events = {}
    waits = []
    for line in lines:
        if line.startswith("BNY_WAIT "):
            waits.append(int(re.search(r"frame=(\d+)", line)[1]))
        if not line.startswith("BNY {"):
            continue
        event = json.loads(line[4:])
        if event["stage"] not in {"survival_hit", "survival_death", "survival_gameover", "survival_settled"}:
            continue
        require(event["stage"] not in events and event["result"] == "PASS" and
                all(event[k] == identity[k] for k in ("build", "seed", "run", "scenario")),
                "repeated or invalid milestone")
        detail = dict(re.findall(r"(\w+)=(-?\d+)", event["detail"]))
        frame = int(detail["fr"])
        require(1 <= frame <= len(samples) and samples[frame-1].tick == event["tick"],
                "milestone and frame disagree")
        events[event["stage"]] = frame
    hit, death, opened, settled = (events["survival_" + key] for key in
                                   ("hit", "death", "gameover", "settled"))
    require(0 < hit < death < opened < settled and waits, "missing camera or wait evidence")
    # A wait at frame N interrupts the interval ending at N + 1. The first
    # deliberate cold validation read starts immediately after 'settled'.
    interrupted = [f for f in waits if hit <= f < settled]
    require(not interrupted, f"profile overlay during encounter at {interrupted[:5]}")
    require(all(s.phase == "active" and s.tick_delta is not None for s in samples[hit:settled]),
            "camera interrupted by capture, loading, reset or pause")
    camera = stats(samples[death:opened], header)
    first = samples[death-1]
    return dict(run=folder.name, death_frame=death, death_tick=first.tick,
                first_frame_ms=first.dt / 1000, game_over_frame=opened,
                profile_overlays=len(interrupted),
                max_ms_from_hit_to_death=max(s.dt for s in samples[hit:death]) / 1000,
                camera_frames=camera["frames"], camera_seconds=camera["seconds"],
                camera_ms=camera["frame_ms"], camera_over_100ms=camera["stalls_100ms"],
                worst=camera["worst"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    print(json.dumps(measure(parser.parse_args().folder), indent=2))
