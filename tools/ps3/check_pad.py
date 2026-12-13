"""Check physical libio assignment, movement, menus and controller recovery."""
import json
from pathlib import Path
import re
import sys


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


FIELDS = "f seat pads port gen controls menu play level s pause inv shop hp mp items weapon x16 y16".split()


def verify(records):
    require(records, "no physical observations")
    frames = {}
    last = {}
    observed = {}
    last_frame = 0
    for sample in records:
        require(set(sample) == set(FIELDS), "missing physical state fields")
        frame, seat, pads, port, gen = (sample[key] for key in FIELDS[:5])
        require(0 < frame and frame >= last_frame and 0 <= seat < 4, "invalid sample order or seat")
        last_frame = frame
        require(0 <= pads < 128 and 0 <= port <= 7 and
                ((port == gen == 0) or (port and gen > 0 and pads & (1 << (port-1)))),
                "invalid physical attachment")
        require(0 <= sample["controls"] <= 127 and (port or not sample["controls"]),
                "input without an attached device")
        require(all(sample[k] in (0, 1) for k in ("menu", "play", "s", "pause", "inv", "shop"))
                and not (sample["menu"] and sample["play"]), "invalid game phase")
        if port:
            require(port not in frames.setdefault(frame, set()), "same device assigned twice")
            frames[frame].add(port)

        evidence = observed.setdefault(seat, dict(menu=False, gameplay=False, moved=False,
            inventory=False, paused=False, resumed=False, disconnected=False,
            reclaimed=False, moved_after_reclaim=False, shop=False))
        prev = last.get(seat)
        if prev:
            require(prev["f"] < frame, "duplicate seat sample")
        evidence["menu"] |= bool(sample["menu"] and pads)
        if sample["play"]:
            if port:
                evidence["gameplay"] = True
                evidence["inventory"] |= bool(sample["inv"])
                evidence["shop"] |= bool(sample["shop"])
                evidence["paused"] |= bool(sample["pause"])
                evidence["resumed"] |= evidence["paused"] and not sample["pause"]
                lost = evidence.get("lost_attachment")
                if lost and lost != [port, gen]:
                    evidence["reclaimed"] = True
            if prev and prev["play"]:
                if prev["port"] and not pads & (1 << (prev["port"]-1)):
                    evidence["lost_attachment"] = [prev["port"], prev["gen"]]
                    evidence["disconnected"] = True
                if (port and not sample["pause"] and not prev["pause"] and
                        prev["controls"] & 1 and sample["hp"] > 0 and
                        all(prev[k] == sample[k] for k in ("level", "s", "port", "gen"))):
                    delta = sum((sample[k]-prev[k])**2 for k in ("x16", "y16"))
                    if delta >= 16**2:
                        evidence["moved"] = True
                        evidence["moved_after_reclaim"] |= evidence["reclaimed"]
        last[seat] = sample
    return observed


def check(folder):
    info = json.loads((folder / "build.json").read_bytes())
    require(folder.name == info["run"] and info["scenario"] == "padcheck"
            and info["configuration"] == "Debug", "wrong pad test build")
    rows = []
    with (folder / "tty.log").open(encoding="utf-8", errors="replace") as log:
        for line in log:
            if not line.startswith("BNY {"):
                continue
            event = json.loads(line[4:])
            require(all(event[k] == info[k] for k in ("run", "build", "scenario", "seed"))
                    and event["result"] == "PASS", "invalid event identity or failed stage")
            if event["stage"] == "progress" and event["detail"].startswith("event=ds3 "):
                pairs = re.findall(r" (\w+)=(-?\d+)(?= |$)", event["detail"])
                require(len(pairs) == len(FIELDS), "malformed physical evidence")
                rows.append({k: int(v) for k, v in pairs})
    result = verify(rows)
    (folder / "physical.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    required = ("menu", "gameplay", "moved", "inventory", "paused", "resumed",
                "disconnected", "reclaimed", "moved_after_reclaim")
    missing = [k for k in required if not result.get(0, {}).get(k)]
    require(not missing, "missing physical player 1 checks " + ", ".join(missing))
    print("PASS libio player 1 assignment, movement, inventory, pause and reconnection")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
