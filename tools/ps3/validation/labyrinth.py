"""Compare complete Debug HDD walk routes. Run with one or more run folders."""
import argparse
import csv
import json
import re
from statistics import median
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "platform/ps3/metrics"))
from summary import decode, quantile, require

ROOMS = ("Pillar room", "West hall", "East pillars", "East hall",
         "South bridge", "NW corridor", "SW chamber")


RENDER = re.compile(
    r"BNY_RENDER f=(\d+) entities=(\d+) vox=(\d+),(\d+) sprites=(\d+),(\d+) "
    r"matrix=(\d+) light=(\d+) submit=(\d+) cull=(\d+) world=(\d+) quads=(\d+),(\d+)")
PHASES = ("entities_us", "voxel_calls", "voxel_us", "sprite_calls", "sprite_us",
          "matrix_us", "light_us", "submit_us", "cull_us", "world_us",
          "quad_batches", "quad_upload_us")
MODEL = re.compile(r"BNY_MODELCOST f=(\d+) faces=(\d+) blocks=(\d+) emit=(\d+) calls=(\d+)")
MODEL_PHASES = ("face_us", "block_us", "mesh_us", "mesh_calls")
PACING = re.compile(
    r"BNY_PACING i=(\d+) flips=(\d+) us=(\d+) cadence=(\d+),(\d+),(\d+),(\d+) "
    r"backend_us=(\d+) scanout_us=(\d+)")
QUEUE = re.compile(r"BNY_QUEUE i=(\d+) phase_us=(\d+) missed_us=(\d+) behind=(\d+) unknown=(\d+)")


def display_windows(lines, groups):
    """Match measured changes on screen to each game-loop sample window."""
    logs = [line for line in lines if line.startswith("BNY_PACING ")]
    queues = [line for line in lines if line.startswith("BNY_QUEUE ")]
    require(not logs or len(logs) == len(groups), "incomplete display trace")
    require(not queues or len(queues) == len(logs), "incomplete submission trace")
    for i, group in enumerate(groups):
        # Old logs have only periodic flip totals. Never infer perfect
        # presentation from a good average frame rate.
        fields = dict(display_fps=None, single_refresh=None, double_refresh=None,
                      longer_refresh=None, backend_ms=None, scanout_ms=None,
                      queue_phase_ms=None, missed_phase_ms=None, submitted_late=None)
        if logs:
            match = PACING.fullmatch(logs[i])
            require(match, "malformed display trace")
            index, n, us, single, double, longer, bad, backend, scanout = map(int, match.groups())
            require(i == index and n == group["frames"] and n > 0 and us > 0,
                    "display window mismatch")
            require(not bad and n == single + double + longer, "invalid display intervals")
            fields.update(display_fps=round(n * 1e6 / us, 2), single_refresh=single,
                          double_refresh=double, longer_refresh=longer,
                          backend_ms=round(backend / n / 1000, 3),
                          scanout_ms=round(scanout / n / 1000, 3))
            if queues:
                match = QUEUE.fullmatch(queues[i])
                require(match, "malformed submission trace")
                index, phase, missed, late, unknown = map(int, match.groups())
                drops = double + longer
                require(index == i and not unknown and late <= drops and
                        late * 16684 <= missed <= phase and (drops or not missed),
                        "invalid flip submission phase")
                fields.update(queue_phase_ms=round(phase / n / 1000, 3),
                              missed_phase_ms=round(missed / drops / 1000, 3) if drops else None,
                              submitted_late=late)
        group.update(fields)


def render_samples(lines):
    samples = {}
    for line in lines:
        if line.startswith("BNY_RENDER "):
            event = RENDER.fullmatch(line)
            require(event is not None, "invalid renderer sample")
            frame, *values = map(int, event.groups())
            require(frame > 0 and frame not in samples, "invalid renderer frame")
            samples[frame] = values
        elif line.startswith("BNY_MODELCOST "):
            event = MODEL.fullmatch(line)
            require(event is not None, "invalid voxel timings")
            frame, *values = map(int, event.groups())
            require(frame in samples and len(samples[frame]) == len(PHASES),
                    "orphan or duplicate voxel timings")
            samples[frame].extend(values)
    return samples


def render_window(samples, start, end):
    # profileFrame increments before printing. Replay offsets are zero-based.
    # Inclusive timers overlap. Never sum them or treat missing samples as 0 us.
    rows = [row for f, row in samples.items() if start < f <= end]
    models = [row[len(PHASES):] for row in rows if len(row) > len(PHASES)]
    return dict(render_samples=len(rows), model_samples=len(models), **{
        "median_" + key: median(row[i] for row in rows) if rows else None
        for i, key in enumerate(PHASES)}, **{
        "median_" + key: median(row[i] for row in models) if models else None
        for i, key in enumerate(MODEL_PHASES)})


def read(path, render=False):
    identity = json.loads((path / "build.json").read_text(encoding="utf-8-sig"))
    lines = (path / "tty.log").read_text(encoding="utf-8-sig", errors="replace").splitlines()
    head, frames, _ = decode(lines, identity)
    samples = render_samples(lines) if render else {}
    probe = (path / "labyrinth-probe.txt").read_text().strip()
    track = probe == "track -1 -1 0 0 0"
    east = track or probe == "east -1 -1 0 0 0"
    expected, minimum_us = (4, 6000000) if east else (21, 1600000)
    require(east or probe in ("route -1 -1 0 0 0", "route -1 -1 0 0 1"),
            "supply a multi-point Labyrinth route")
    groups = []
    previous = 0
    for line in lines:
        if not line.startswith("BNY {"):
            continue
        event = json.loads(line[4:])
        require(event["result"] == "PASS" and event["run"] == head["run"]
                and event["build"] == head["build"], "failed or mismatched replay")
        if not event.get("detail", "").startswith("event=view "):
            continue
        v = dict(pair.split("=") for pair in event["detail"].split())
        i, start, n, us = (int(v[k]) for k in ("i", "start", "f", "us"))
        if track and i == 3:
            require(us >= 18000000, "incomplete extended movement")
        require(i == len(groups) and i < expected and start > previous and n > 0 and us >= minimum_us,
                "incomplete or reordered sampling window")
        previous = start + n
        section = frames[start:previous]
        require(len(section) == n and all(f.failures == 0 and f.phase in
                ("active", "quiet", "combat", "late") for f in section), "invalid gameplay frames")
        for key, field in (("tri", "triangles"), ("draws", "draws"), ("wait_us", "wait_us")):
            require(sum(getattr(f, field) for f in section) // n == int(v[key]),
                    f"counter mismatch in view {i} ({key})")
        times = sorted(f.dt for f in section)
        room = ("East moving" if i == 3 else "East hall") if east else ROOMS[i//3]
        if track and i == 3:
            room = "East extended"
        groups.append(dict(room=room, x=float(v["x"]), y=float(v["y"]),
                           yaw=float(v["yaw"]), pitch=float(v["pitch"]), frames=n, us=us,
                           fps=round(n*1e6/us, 2), tps=round(int(v["ticks"])*1e6/us, 2),
                           p95_ms=round(quantile(times, .95)/1000, 2),
                           worst_ms=round(times[-1]/1000, 2),
                           over20ms=sum(t > 20000 for t in times),
                           triangles=int(v["tri"]), draws=int(v["draws"]),
                           wait_ms=int(v["wait_us"])/1000))
        if render:
            groups[-1].update(render_window(samples, start, previous))
            # Presentation and FIFO waiting are measured inside each frame.
            # Remaining wall time also includes scheduling and other stalls.
            remainder = [f.dt-f.wait_us for f in section]
            groups[-1].update(median_excluding_wait_us=median(remainder),
                              over_budget_excluding_wait=sum(us*60>1000000 for us in remainder),
                              over30ms=sum(t>30000 for t in times))
    require(len(groups) == expected, "incomplete route")
    display_windows(lines, groups)
    return head, groups


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("paths", nargs="+", type=Path)
    p.add_argument("--csv", type=Path)
    p.add_argument("--render", action="store_true",
                   help="include sampled PPU medians in CSV (inclusive timers overlap)")
    args = p.parse_args()
    if args.render and not args.csv:
        p.error("--render needs --csv")
    runs = [read(path, args.render) for path in args.paths]
    base, views = runs[0]
    for head, rows in runs:
        require(len(rows) == len(views), "compare only runs of the same route")
        require(all(head[k] == base[k] for k in ("seed", "width", "height")), "incompatible runs")
        for a, b in zip(views, rows):
            require(a["room"] == b["room"], "incompatible route lengths")
            if a["room"] in ("East moving", "East extended"):
                continue  # Final pose varies with the tick at the end of the sweep.
            if any(abs(a[k]-b[k]) >= .1 for k in ("x", "y", "yaw", "pitch")):
                print(f"Camera moved in {b['room']} at {b['yaw']} degrees in {head['run']}. "
                      "Exclude this pair from direct comparisons.", file=sys.stderr)
        fps = sum(r["frames"] for r in rows)*1e6/sum(r["us"] for r in rows)
        print(head["run"], head["build"], f"{fps:.2f} FPS, slowest {min(r['fps'] for r in rows):.2f}")
    print("Room           Tile            Yaw   " + "  ".join(h["run"][:6] for h, _ in runs) +
          "  Last run P95 (ms)")
    for i, v in enumerate(views):
        print(f"{v['room']:14} {v['x']:5.2f},{v['y']:5.2f}  {v['yaw']:5.1f}  " +
              "  ".join(f"{rows[i]['fps']:6.2f}" for _, rows in runs) +
              f"  {runs[-1][1][i]['p95_ms']:7.2f}")
    if args.csv:
        with args.csv.open("w", encoding="utf-8", newline="") as stream:
            out = csv.DictWriter(stream, fieldnames=["run", "build", *views[0]])
            out.writeheader()
            for head, rows in runs:
                for r in rows:
                    out.writerow(dict(run=head["run"], build=head["build"], **r))


if __name__ == "__main__":
    main()
