"""Separate travel and ladder transitions using reported game ticks."""
import argparse
import json
import re
from pathlib import Path

from summary import decode, require, stats


def windows(samples, events, header, detour=False):
    # Ticks before the gameplay reset are menu ticks. Select the gameplay
    # suffix only. No frame is removed based on its cost.
    starts = [i for i, s in enumerate(samples) if s.tick_delta is None]
    require(len(starts) <= 1, "multiple resets need explicit floor identities")
    play = samples[starts[0]:] if starts else samples
    route = [event for event in events if event['stage'] in ('walk_start', 'walk_ladder', 'walk_floor')]
    require(route and len(route) % 3 == 0, "incomplete walk")
    # Secret floor 3 and the following regular floor use the same numeric
    # level. The event's separate track flag disambiguates them.
    path = [(0, 0), (0, 1), (0, 2), (1, 3), (0, 3)]
    if detour:
        require(len(route) == 3 * (len(path) - 1), "incomplete Gnomish Mines detour")
    totals = {'travel': [], 'transition': []}
    trips = []
    previous = 0
    for i in range(0, len(route), 3):
        rows = route[i:i+3]
        require([e['stage'] for e in rows] == ['walk_start', 'walk_ladder', 'walk_floor'],
                "wrong event ordering")
        lo, mid, hi = [e['tick'] for e in rows]
        require(previous <= lo < mid < hi, "invalid arrival ticks")
        levels = [int(re.search(r'\blevel=(\d+)\b', e['detail'])[1]) for e in rows]
        if detour:
            index = i // 3
            track = [re.search(r"\bs=([01])\b", e["detail"]) for e in rows]
            require(all(track), "missing route track")
            itinerary = [(int(t[1]), level) for t, level in zip(track, levels)]
            require(itinerary == [path[index], path[index], path[index+1]], "invalid detour track")
        else:
            require(levels == [levels[0], levels[0], levels[0] + 1], "invalid arrival level")
        previous = hi
        trip = dict(origin=levels[0], destination=levels[-1], ticks=[lo, mid, hi])
        if detour:
            trip.update(from_secret=bool(path[index][0]), to_secret=bool(path[index+1][0]))
        for label, a, b in (('travel', lo, mid), ('transition', mid, hi)):
            section = [s for s in play if a < s.tick <= b and s.phase != "capture"]
            require(section, "no frames in " + label)
            require(all(s.phase in ('loading', 'active') for s in section), "unexpected gameplay phase")
            totals[label].extend(section)
            trip[label] = stats(section, header)
        trips.append(trip)
    report = {name: stats(section, header) for name, section in totals.items()}
    report['trips'] = trips
    report['capture_seconds'] = sum(s.dt for s in play if s.phase == 'capture') / 1e6
    return report


def combat(samples, events, header, read_check=None):
    # Two distinct resets bracket a complete Wizard game and its restart.
    resets = [i for i, s in enumerate(samples) if s.tick_delta is None]
    require(len(resets) == 2, "expected start and restart")
    arena = samples[resets[0]:resets[1]]
    stages = ['survival_ready', 'survival_cast', 'survival_hit', 'survival_death']
    fight = [event for event in events if event['stage'] in stages]
    require([event['stage'] for event in fight] == stages, "incomplete fight")
    ticks = [event['tick'] for event in fight]
    require(all(a < b for a, b in zip(ticks, ticks[1:])), "invalid fight ticks")
    require(arena[0].tick <= ticks[0] and ticks[-1] <= arena[-1].tick, "missing fight samples")
    section = [s for s in arena if ticks[0] < s.tick <= ticks[-1]]
    require(section and all(s.phase in ('active', 'capture') for s in section), "unexpected fight phase")
    live = [s for s in section if s.phase != 'capture']
    # The native test deliberately cold-reads the first-floor save after
    # capture. Its next submission includes that check. Only split this
    # specific interval when a read marker matches the readiness event.
    probe = None
    if read_check and live and (live[0].frame, ticks[0]) == (read_check[0] + 1, read_check[1]):
        probe = live.pop(0)
    require(live, "no active fight frames")
    result = dict(ticks=ticks, encounter=stats(live, header),
                  capture_seconds=sum(s.dt for s in section if s.phase == 'capture') / 1e6)
    if probe:
        result['cold_check_interval'] = dict(frame=probe.frame, ms=probe.dt/1000)
    return result


def measure(path):
    build = json.loads((path / 'build.json').read_bytes())
    result = json.loads((path / 'assessment.json').read_bytes())
    require(build['run'] == result['run'] == path.name and result['status'] == 'PASS' and
            build['scenario'] in ('walk', 'journey', 'detour', 'citadel', 'survival', 'nativedeath'), 'need a passing DEX route or survival run')
    with (path / 'tty.log').open(encoding='utf-8-sig', errors='replace') as log:
        header, samples, dropped = decode(log, build)
    require(dropped == 0, "missing samples")
    if build['scenario'] in ('survival', 'nativedeath'):
        read_check = None
        if build['scenario'] == 'nativedeath':
            ready = next(e for e in result['events'] if e['stage'] == 'survival_ready')
            frame = re.search(r'\bfr=(\d+)\b', ready['detail'])
            if frame:
                marker = f"BNY_WAIT frame={frame[1]} tick={ready['tick']} write=0"
                with (path / 'tty.log').open(encoding='utf-8-sig', errors='replace') as log:
                    if any(line.strip() == marker for line in log):
                        read_check = int(frame[1]), ready['tick']
        report = combat(samples, result['events'], header, read_check)
    else:
        report = windows(samples, result['events'], header, build['scenario'] == 'detour')
    report['identity'] = header
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    args = parser.parse_args()
    print(json.dumps(measure(args.run), indent=2))
