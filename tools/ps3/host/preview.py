"""Estimate static route costs for fixed seeds. Never records gameplay proof."""
import argparse
from collections import defaultdict
import json
import re
import subprocess
import time
import uuid

from lan import stage_profile
from test import (ACTION_FLOORS, BASE_CONTENT, BASE_FLOORS, CONTENT, OUT, ROOT, WALK_FLOORS,
                  archive, digest, map_seeds, stage)


def verify_known(maps):
    """Compare only contiguous prefixes, because skipped floors can change later treasure placement."""
    matched = 0
    for key, group in maps.items():
        if key not in BASE_FLOORS:
            continue
        baseline = [BASE_FLOORS[key]] + ACTION_FLOORS[key] + WALK_FLOORS.get(key, [])
        procedural = (level for level in range(1, len(baseline) + 1) if level % 5)
        for expected, row in zip(procedural, group):
            if row["level"] != expected:
                break
            actual = (row["map_seed"], row["preparation_tiles"])
            if actual != baseline[expected - 1]:
                raise RuntimeError(f"preview diverged from Windows reference at {key}/{expected}: {actual}")
            matched += 1
    return matched


def survey(seeds, levels, timeout):
    if (not seeds or len(set(seeds)) != len(seeds) or not levels or sorted(set(levels)) != levels or
            any(not 0 < n < 2**31 for n in seeds) or len(seeds) * len(levels) > 4096 or
            any(n < 1 or n > 34 or n % 5 == 0 or n == 24 for n in levels)):
        raise ValueError("supply up to 4096 distinct previews with ascending procedural levels")
    root = OUT / "host/build"
    exe = root / "Release/barony_preview.exe"
    if not exe.is_file() or exe.resolve() != exe:
        raise FileNotFoundError("build the isolated barony_preview CMake target first")
    reference = json.loads((exe.parent / "reference.json").read_text())
    if reference["configuration"] != "Release":
        raise ValueError("expected a Release reference build")
    dlls = {name: record for name, record in reference["files"].items() if name.lower().endswith(".dll")}
    for name, record in dlls.items():
        if digest(exe.parent / name) != record["sha256"].lower():
            raise RuntimeError(f"stale host dependency {name}")
    imports = subprocess.check_output([(root / "dumpbin.path").read_text().strip(), "/nologo",
                                       "/imports", exe], text=True, errors="replace")
    if re.search(r"\bSDLNet_(UDP_|Resolve|TCP_Open|GetLocalAddresses)", imports):
        raise RuntimeError("unrestricted SDL_net imports")
    dlls[exe.name] = {"sha256": digest(exe)}
    exe, hashes = archive(exe, dict(configuration="Release", files=dlls))
    data = stage(CONTENT.parent / "archive", True)
    if data["content_sha256"] != BASE_CONTENT:
        raise RuntimeError("unknown private content fingerprint")
    folder = OUT / "previews" / uuid.uuid4().hex
    if folder.resolve() != folder:
        raise ValueError("redirected output path")
    profile = folder / "profile"
    stage_profile(profile)
    print("PREVIEW ONLY", folder, flush=True)
    requests = []
    for key in seeds:
        stream = map_seeds(key, max(levels))
        requests.extend((key, level, stream[level]) for level in levels)
    (profile / "preview.request").write_text("".join(f"{k} {l} {s}\n" for k, l, s in requests))
    checkout = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    meta = dict(data, preview_only=True, gameplay_evidence=False, binaries=hashes,
                checkout_at_launch=checkout,
                archive=exe.parent.relative_to(OUT).as_posix(), seeds=seeds, levels=levels)
    (folder / "inputs.json").write_text(json.dumps(meta, indent=2))
    started = time.monotonic()
    subprocess.run([exe, "-windowed", "-nosound", f"-datadir={CONTENT}"], cwd=profile,
                   timeout=timeout, check=True)
    log = (profile / "log.txt").read_text(errors="replace")
    if ("items.json hash verified successfully." not in log or
            "shutting down SDL and its subsystems..." not in log or
            "[PhysFS]: De-initializing..." not in log or "No player or gameplay evidence." not in log):
        raise RuntimeError("incomplete preview or shutdown")
    rows = [tuple(map(int, line.split())) for line in (profile / "preview.rows").read_text().splitlines()]
    if [row[:3] for row in rows] != requests or any(len(row) != 9 or not row[3] for row in rows):
        raise RuntimeError("missing or reordered generation result")
    fields = ("level", "map_seed", "preparation_tiles", "cost", "length", "monsters", "minotaur", "alternate")
    maps = defaultdict(list)
    for key, *values in rows:
        maps[key].append(dict(zip(fields, values)))
    matched = verify_known(maps)
    scores = {}
    for key, group in maps.items():
        costs = [row["cost"] + 25 * row["minotaur"] for row in group]
        scores[key] = (max(costs) * 3 + sum(costs), max(costs), sum(costs))
    order = sorted(maps, key=scores.get)
    result = dict(preview_only=True, gameplay_evidence=False, elapsed=round(time.monotonic() - started, 3),
                  order=order, score=scores, estimates=maps, known_hash_matches=matched)
    (folder / "preview.json").write_text(json.dumps(result, indent=2))
    for key in order[:10]:
        print(f"{key}: estimated costs {scores[key]}", [row["cost"] for row in maps[key]])
    print(f"{len(rows)} previews, {matched} reference hashes in {result['elapsed']} seconds. No game started.")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--seeds", nargs="+", type=int, default=[123456, 371970])
    p.add_argument("--count", type=int, default=1, help="consecutive keys starting at each seed")
    p.add_argument("--levels", nargs="+", type=int, default=[16, 17, 18, 19])
    p.add_argument("--timeout", type=int, default=300)
    args = p.parse_args()
    if not 1 <= args.count <= 4096 or args.timeout <= 0:
        p.error("count must be 1..4096 and timeout must be positive")
    survey([s + i for s in args.seeds for i in range(args.count)], args.levels, args.timeout)
