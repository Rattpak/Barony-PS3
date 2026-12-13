"""Summarize sampled Debug game-loop work by verified presentation phase."""

import argparse
import json
from collections import defaultdict
from pathlib import Path
from statistics import median

from summary import decode, require

GROUPS = {
    "outer": ("network", "events", "callbacks", "body"),
    "logic": ("simulation", "prologue", "camera_and_timers", "player_update",
              "entities", "network_updates", "inventory", "epilogue"),
    "camera": ("views", "cameras", "visibility_lights", "raycast", "world", "entities_end"),
    "hud": ("widgets", "hud_input", "static_hud", "hud_gui", "notifications_and_cursor"),
    "swap": ("pre_swap", "present", "screenshots", "limiter", "cleanup"),
}
WIDTHS = {name: len(columns) for name, columns in GROUPS.items()}
WIDTHS.update(f=1, t=1, menu=1, total=1, ticks=2)
UI_FIELDS = ("hits", "misses", "builds", "build_us")


def parse(line):
    require(len(line) <= 512, "oversized timing record")
    fields = {}
    for token in line.split()[1:]:
        key, _, value = token.partition("=")
        data = value.split(",")
        width = 2*len(UI_FIELDS) if key == "ui" else WIDTHS.get(key)
        require(key not in fields and len(data) == width, f"invalid timing field {key!r}")
        require(all(x.isascii() and x.isdigit() and int(x)<2**32 for x in data),
                f"invalid timing value in {key!r}")
        fields[key] = tuple(map(int, data))
    ui = fields.pop("ui", None)
    require(fields.keys() == WIDTHS.keys(), "incomplete timing record")
    require(fields["menu"][0] in (0, 1), "invalid menu flag")
    total = fields["total"][0]
    require(total > 0, "engine clock did not advance")
    row = dict(loop=total, ticks=fields["ticks"][0], dropped=fields["ticks"][1])
    for group, columns in GROUPS.items():
        row.update(zip(columns, fields[group]))
    # Every duration is independently truncated to microseconds. Nested
    # intervals are already included in the outer values and are not additive.
    require(abs(total-sum(fields["outer"]+fields["swap"])) <= 9, "engine clocks inconsistent")
    require(row["simulation"] <= row["events"] and row["cameras"] <= row["body"],
            "nested engine interval out of bounds")
    row["events_other"] = row["events"] - row["simulation"]
    row["body_other"] = max(0, row["body"] - row["cameras"] - sum(fields["hud"]))
    if ui:
        row["ui"] = {}
        for kind, offset in (("images", 0), ("text", len(UI_FIELDS))):
            group = dict(zip(UI_FIELDS, ui[offset:]))
            require(group["builds"] or not group["build_us"], "time without UI build")
            row["ui"][kind] = group
    return fields["f"][0], fields["t"][0], row


def cache_stats(rows, kind):
    work = [(frame, row["ui"][kind]) for frame, row in rows]
    totals = {k: sum(row[k] for _, row in work) for k in UI_FIELDS}
    calls = totals["hits"] + totals["misses"]
    return dict(totals=totals, hit_fraction=totals["hits"]/calls if calls else None,
                worst=[dict(frame=frame, **row)
                       for frame, row in sorted(work, key=lambda x: -x[1]["build_us"])[:5]
                       if row["builds"]])


def summarize(rows):
    timing = {key: [row[key] for _, row in rows] for key in rows[0][1]
              if key not in {"ticks", "dropped", "views", "ui"}}
    result = {
        "samples": len(rows),
        "first": rows[0][0], "last": rows[-1][0],
        "ticks": sum(row["ticks"] for _, row in rows),
        "dropped_ticks": sum(row["dropped"] for _, row in rows),
        "cameras": sum(row["views"] for _, row in rows),
        "median_ms": {key: median(values)/1000 for key, values in timing.items()},
        "worst": [dict(frame=f, tick_count=row["ticks"], loop_ms=row["loop"]/1000,
                       events_ms=row["events"]/1000, body_ms=row["body"]/1000,
                       swap_ms=row["present"]/1000)
                  for f, row in sorted(rows,key=lambda x: -x[1]["loop"])[:3]],
    }
    # Sampled loops over-represent stalls. Separate the same 100 ms boundary
    # as the on-device sampling rule and skip frames that discarded ticks.
    steady = [row for _, row in rows if row["loop"] < 100000 and not row["dropped"]]
    ticks = [row for row in steady if row["ticks"]]
    if ticks:
        result["steady_tick"] = dict(
            samples=len(ticks),
            ticks=sum(row["ticks"] for row in ticks),
            median_ms={k: median(row[k]/row["ticks"] for row in ticks)/1000
                       for k in GROUPS["logic"]})
    if "ui" in rows[0][1]:
        result["ui"] = {kind: cache_stats(rows, kind) for kind in ("images", "text")}
    return result


def match(lines, samples):
    phases = defaultdict(list)
    previous = count = 0
    has_ui = None
    for line in lines:
        if not line.startswith("BNY_LOOP "):
            continue
        frame, tick, row = parse(line)
        if has_ui is None:
            has_ui = "ui" in row
        require(("ui" in row) == has_ui, "mixed engine timing formats")
        count += 1
        require(count <= 1024 and previous < frame <= len(samples), "timing record ordering invalid")
        previous = frame
        require(tick == samples[frame-1].tick, f"tick differs at frame {frame}")
        phases[samples[frame-1].phase].append((frame, row))
    require(phases, "missing engine timing records")
    return {phase: summarize(rows) for phase, rows in phases.items()}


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
        raise SystemExit(f"engine timing invalid  {err}") from None
