"""Validate the isolated PS3 bar stress test and its two saved floors."""
import argparse
import json
from pathlib import Path
import struct
import sys
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "platform/ps3/metrics"))
import heap


def bank(path):
    raw = path.read_bytes()
    tag, slot, seq, _, size, crc = struct.unpack("<4sIIQII", raw[:28])
    if (tag != b"BNY1" or slot != int(path.name[1:4]) or not seq or
            size != len(raw) - 28 or zlib.crc32(raw[:24] + raw[28:]) != crc):
        raise ValueError(f"Invalid save journal in {path.name}")
    return seq, json.loads(raw[28:])


def check(run, original):
    identity = json.loads((run / "build.json").read_bytes())
    result = json.loads((run / "assessment.json").read_bytes())
    if (identity["scenario"] != "walk" or identity["configuration"] != "Debug" or
            not identity["devHDD"] or identity["nativeOrigin"] or result["status"] != "PASS" or
            identity["run"] != run.name or result["run"] != run.name or
            result["build"] != identity["build"] or result["environment"] != "DEX" or
            (run / "termination.txt").read_text().strip() != "Exited"):
        raise ValueError("Expected successful Debug HDD walk on a disposable profile")

    lines = (run / "tty.log").read_text(errors="replace").splitlines()
    points, _ = heap.collect(lines, identity)
    events = [(n, json.loads(line[4:])["detail"]) for n, line in enumerate(lines, 1)
              if line.startswith("BNY {")]
    start, = [n for n, info in events if info.startswith("slide=repeat ")]
    end, = [n for n, info in events if info == "event=bars updates=1536"]
    descend, = [n for n, info in events if info == "event=descend"]
    arrive, = [n for n, info in events if info == "event=arrived"]
    if not start < end < descend < arrive:
        raise ValueError("Invalid probe order")
    section = [p for p in points if start < p["line"] < end and p["stage"] == "progress"]
    if len(section) < 4:
        raise ValueError("Missing memory checkpoints during bar updates")
    if any(p["arena"] > section[0]["arena"] for p in section[1:]):
        raise ValueError("Heap arena grew during the bar stress test")

    generation, source = bank(original)
    journals = sorted((bank(p) for p in (run / "profile").glob(original.stem[:-1] + "[AB].BIN")),
                      key=lambda entry: entry[0])
    if len(journals) != 2 or source["gamekey"] != identity["seed"]:
        raise ValueError("Expected both banks of the supplied character")
    saves = []
    for offset, (current, data) in enumerate(journals):
        if (current != generation + offset + 1 or data["gamekey"] != source["gamekey"] or
                data["dungeon_lvl"] != source["dungeon_lvl"] + offset or
                (not offset and data["mapseed"] != source["mapseed"])):
            raise ValueError("Stale or incorrect replay save")
        actor = data["players"][0]
        label = "destination" if offset else "baseline"
        observed = [dict(part.split("=", 1) for part in info.split()) for n, info in events
                    if info.startswith(f"event={label} ") and (n > arrive if offset else n < start)]
        if not observed or any(int(row["lv"]) != data["dungeon_lvl"] or
                               int(row["seed"]) != data["mapseed"] for row in observed):
            raise ValueError(f"Journal does not match the {label} floor on the PS3")
        saves.append(dict(level=data["dungeon_lvl"], seed=data["mapseed"], hp=actor["stats"]["HP"],
                          followers=len(actor["followers"]), generation=current))
    return dict(run=run.name, updates=1536, heap_samples=section,
                live_change=section[-1]["live"] - section[0]["live"],
                warmed_live_change=section[-1]["live"] - section[1]["live"],
                arena_change=section[-1]["arena"] - section[0]["arena"],
                xdr_free_change=section[-1]["available"] - section[0]["available"], saves=saves)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("original", type=Path)
    args = parser.parse_args()
    print(json.dumps(check(args.run, args.original), indent=2))
