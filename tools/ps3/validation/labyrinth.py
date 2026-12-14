"""Compare complete Debug HDD walk routes. Run with one or more run folders."""
import argparse
import csv
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "platform/ps3/metrics"))
from summary import decode, quantile, require

ROOMS = ("Pillar room", "West hall", "East pillars", "East hall",
         "South bridge", "NW corridor", "SW chamber")


def read(path):
    identity = json.loads((path / "build.json").read_text(encoding="utf-8-sig"))
    lines = (path / "tty.log").read_text(encoding="utf-8-sig", errors="replace").splitlines()
    head, frames, _ = decode(lines, identity)
    probe = (path / "labyrinth-probe.txt").read_text().strip()
    east = probe == "east -1 -1 0 0 0"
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
        groups.append(dict(room=room, x=float(v["x"]), y=float(v["y"]),
                           yaw=float(v["yaw"]), pitch=float(v["pitch"]), frames=n, us=us,
                           fps=round(n*1e6/us, 2), tps=round(int(v["ticks"])*1e6/us, 2),
                           p95_ms=round(quantile(times, .95)/1000, 2),
                           worst_ms=round(times[-1]/1000, 2),
                           over20ms=sum(t > 20000 for t in times),
                           triangles=int(v["tri"]), draws=int(v["draws"]),
                           wait_ms=int(v["wait_us"])/1000))
    require(len(groups) == expected, "incomplete route")
    return head, groups


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("paths", nargs="+", type=Path)
    p.add_argument("--csv", type=Path)
    args = p.parse_args()
    runs = [read(path) for path in args.paths]
    base, views = runs[0]
    for head, rows in runs:
        require(len(rows) == len(views), "compare only runs of the same route")
        require(all(head[k] == base[k] for k in ("seed", "width", "height")), "incompatible runs")
        for a, b in zip(views, rows):
            if a["room"] == "East moving":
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
