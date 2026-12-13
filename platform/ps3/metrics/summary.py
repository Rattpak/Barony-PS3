"""Summarize a single build-specific DEX telemetry stream. No dependencies."""

import argparse
import base64
import binascii
import json
import math
import struct
from collections import defaultdict
from itertools import groupby
from pathlib import Path
from typing import NamedTuple

PHASES = ("loading", "menu", "active", "quiet", "combat", "late", "paused", "capture")
ACTIVE = frozenset(("active", "quiet", "combat", "late"))
FRAME = struct.Struct(">IQQ10I")
LIMIT = 240_000
SOAK_LIMIT = 480_000
NO_MEMORY = 0xffffffff


class Sample(NamedTuple):
    frame: int
    phase: str
    dt: int
    wait_us: int
    tick: int
    draws: int
    triangles: int
    uploads: int
    waits: int
    failures: int
    textures: int
    peak_textures: int
    local: int
    available: int
    tick_delta: int | None


def require(condition, message):
    if not condition:
        raise ValueError(message)


def decode(lines, identity, partial=False):
    samples = []
    limit = SOAK_LIMIT if identity["scenario"] == "soak" else LIMIT
    header = None
    end = None
    for number, line in enumerate(lines, 1):
        if not line.startswith("BNY_METRICS "):
            continue
        where = f"line {number}"
        require(len(line) <= 512, f"{where} oversized metric")
        fields = line.split()
        require(len(fields) >= 4 and fields[1] == "1", f"{where} malformed metric version")
        require(fields[2] == identity["run"], f"{where} stale or mixed run IDs")
        require(end is None, f"{where} record after end")
        if fields[3] == "start":
            require(not header and len(fields) == 15, f"{where} missing or duplicate header")
            require(fields[4:6] == [identity["build"], identity["scenario"]] and
                    int(fields[6]) == identity["seed"], f"{where} identity mismatch")
            previous, width, height, total, available, capacity, local = map(int, fields[7:14])
            require(0 <= previous <= 0xffffffff and 0 < width <= 4096 and 0 < height <= 4096,
                    f"{where} invalid dimensions or tick")
            require(0 <= local <= capacity and
                    (0 <= available <= total or (not total and available == NO_MEMORY)),
                    f"{where} invalid initial memory")
            header = dict(run=fields[2], build=fields[4], scenario=fields[5], seed=int(fields[6]),
                          width=width, height=height, settings=fields[14], initial_tick=previous,
                          xdr_total=total or None, xdr_available=available if total else None,
                          rsx_capacity=capacity, rsx_initial_payload=local)
            continue
        require(header and len(fields) == 6, f"{where} missing header or malformed record")
        if fields[3] == "end":
            end, dropped = map(int, fields[4:])
            require(end == len(samples) and dropped >= 0, f"{where} invalid end count")
            continue
        require(fields[3] == "frames" and int(fields[4]) == len(samples)+1,
                f"{where} missing, duplicate or out-of-order samples")
        data = base64.b64decode(fields[5], altchars=b"-_", validate=True)
        require(FRAME.size <= len(data) <= 5*FRAME.size and not len(data) % FRAME.size,
                f"{where} invalid frame payload")
        for phase, dt, wait, tick, *counters in FRAME.iter_unpack(data):
            require(len(samples) < limit and phase < len(PHASES), f"{where} invalid frame or phase")
            require(0 < dt < 2**63 and wait < 2**63, f"{where} non-monotonic clock")
            require(counters[-4] <= counters[-3] <= capacity and counters[-2] <= capacity and
                    (not total or counters[-1] == NO_MEMORY or counters[-1] <= total),
                    f"{where} invalid memory counters")
            delta = (tick - previous) & 0xffffffff
            previous = tick
            samples.append(Sample(len(samples)+1, PHASES[phase], dt, wait, tick, *counters,
                                  delta if delta < 2**31 else None))
    require(header and samples, "no usable samples for this run")
    require(end is not None or partial, "missing telemetry end marker, use --partial for a prefix")
    dropped = dropped if end is not None else None
    require(not dropped or partial, "frame cap exceeded, use --partial for a prefix")
    return header, samples, dropped


def quantile(ordered, fraction):
    index = (len(ordered)-1)*fraction
    below = int(index)
    return ordered[below] + (ordered[math.ceil(index)] - ordered[below]) * (index - below)


def ratio(total, micros):
    return round(total*1_000_000 / micros, 4) if micros else None


def stats(samples, header):
    ordered = sorted(s.dt for s in samples)
    # Time outside instrumented GPU waits still includes OS scheduling,
    # capture overhead and simulation. It cannot establish GPU throughput.
    work = sorted(s.dt - s.wait_us for s in samples if s.wait_us <= s.dt)
    duration = sum(ordered)
    known = [s for s in samples if s.tick_delta is not None]
    ticks = sum(s.tick_delta for s in known)
    tps = ratio(ticks, sum(s.dt for s in known))
    free = [s.available for s in samples if s.available != NO_MEMORY]
    vram = max(s.local for s in samples)
    total = header["xdr_total"]
    return {
        "frames": len(samples),
        "seconds": round(duration/1_000_000, 6),
        "fps": ratio(len(samples), duration),
        "frame_ms": {
            "mean": round(duration/len(samples)/1000, 4),
            "p50": round(quantile(ordered, .50)/1000, 4),
            "p95": round(quantile(ordered, .95)/1000, 4),
            "p99": round(quantile(ordered, .99)/1000, 4),
            "max": ordered[-1]/1000,
        },
        "outside_gpu_wait": {
            "valid_frames": len(work),
            "p50_ms": round(quantile(work, .50)/1000, 4) if work else None,
            "p95_ms": round(quantile(work, .95)/1000, 4) if work else None,
            "within_70hz": sum(us*70 <= 1_000_000 for us in work),
            "within_60hz": sum(us*60 <= 1_000_000 for us in work),
        },
        "over_30fps_budget": sum(us*30 > 1_000_000 for us in ordered),
        "stalls_50ms": sum(us >= 50_000 for us in ordered),
        "stalls_100ms": sum(us >= 100_000 for us in ordered),
        "worst": [dict(frame=s.frame, tick=s.tick, phase=s.phase, ms=s.dt/1000,
                       gpu_wait_ms=s.wait_us/1000, draws=s.draws, uploads=s.uploads)
                  for s in sorted(samples, key=lambda s: -s.dt)[:5]],
        "simulation_ticks": ticks,
        "tick_resets": len(samples)-len(known),
        "ticks_per_second": tps,
        "delta_from_50_tps": round(tps-50, 4) if tps is not None else None,
        "totals": {field: sum(getattr(s, field) for s in samples)
                   for field in ("draws", "triangles", "uploads", "waits", "wait_us", "failures")},
        "memory_bytes": {
            "xdr_min_available": min(free) if free else None,
            "xdr_peak_used": total-min(free) if total and free else None,
            "xdr_missing_samples": len(samples)-len(free),
            "rsx_peak_payload": vram,
            "rsx_min_payload_headroom": header["rsx_capacity"]-vram,
            "sampled_peak_texture_payload": max(s.textures for s in samples),
        },
    }


def summary(directory, partial=False):
    directory = Path(directory)
    identity = json.loads((directory / "build.json").read_text(encoding="utf-8-sig"))
    require(identity["run"] == directory.name and identity["configuration"] == "Debug",
            "run directory or configuration mismatch")
    with (directory / "tty.log").open(encoding="utf-8-sig", errors="replace") as log:
        header, samples, dropped = decode(log, identity, partial)
    phases = defaultdict(list)
    for sample in samples:
        phases[sample.phase].append(sample)
    active = [s for s in samples if s.phase in ACTIVE]
    free = [s.available for s in samples if s.available != NO_MEMORY]
    if header["xdr_available"] is not None:
        free.append(header["xdr_available"])
    xdr_total = header["xdr_total"]
    local = max(header["rsx_initial_payload"], max(s.local for s in samples))
    loading = []
    for is_loading, group in groupby(samples, key=lambda s: s.phase == "loading"):
        if is_loading:
            rows = list(group)
            loading.append(dict(first=rows[0].frame, last=rows[-1].frame,
                                seconds=sum(s.dt for s in rows)/1_000_000))
    return {
        "identity": header, "complete": dropped == 0, "dropped": dropped,
        "recorded": len(samples), "texture_high_water_bytes": samples[-1].peak_textures,
        "recorded_resource_peaks_bytes": {
            "xdr_used": xdr_total-min(free) if xdr_total and free else None,
            "xdr_min_available": min(free) if free else None,
            "rsx_payload": local, "rsx_min_payload_headroom": header["rsx_capacity"]-local,
        },
        "active_gameplay": stats(active, header) if active else None,
        "phases": {name: stats(rows, header) for name, rows in phases.items()},
        "loading_intervals": loading,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="private run directory with build.json and tty.log")
    parser.add_argument("--partial", action="store_true", help="accept an unterminated or capped prefix")
    args = parser.parse_args()
    try:
        print(json.dumps(summary(args.directory, args.partial), indent=2))
    except (ValueError, TypeError, KeyError, OSError, binascii.Error) as error:
        raise SystemExit(f"metrics invalid  {error}") from None
