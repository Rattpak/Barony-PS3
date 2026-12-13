"""Compare completed, private, same-loadout walk or inventory captures.

    python hud.py HOST_DIRECTORY DEX_DIRECTORY walk_floor-6
    python hud.py HOST_DIRECTORY DEX_DIRECTORY inventory

Use the default Cleric or Barbarian controller layouts. Exit code 1 asks
for human review of a missing label, icon coverage or changed stack count.
The result describes one frame. A successful capture from an interrupted
run can be diagnosed, and the overall run verdict is reported separately.
"""

import argparse
from hashlib import sha256
import json
from math import sqrt
from pathlib import Path
import re

from PIL import Image


# Logical centers for the default controller layout. Keep controller glyphs,
# slot borders and the moving hands out of the item comparison.
HOTBAR = ((444, 679), (492, 667), (540, 679), (592, 667), (640, 655),
          (688, 667), (740, 679), (788, 667), (836, 679))
HELD = ((378, 653), (900, 653), (960, 653))
LABELS = {"class": (454, 15, 607, 35), "xp": (717, 15, 831, 35),
          "hp": (21, 641, 53, 661), "mp": (21, 676, 53, 696)}


def logical(image):
    if image.size not in ((1280, 720), (1920, 1080)) or image.mode not in ("RGB", "RGBA"):
        raise ValueError("expected a 720p or 1080p RGB capture")
    data = image.load()
    return lambda x, y: data[(2*x+1)*image.width//2560, (2*y+1)*image.height//1440][:3]


def pixels(host, dex, rect, dx=0):
    x0, y0, x1, y1 = rect
    for y in range(y0, y1):
        for x in range(x0, x1):
            yield host(x, y), dex(x+dx, y)


def colors(samples):
    error = total_a = total_b = count = 0
    for a, b in samples:
        total_a += sum(a)
        total_b += sum(b)
        error += sum(abs(i-j) for i, j in zip(a, b))
        count += 3
    return dict(host_mean=round(total_a/count, 3), dex_mean=round(total_b/count, 3),
                rgb_mae=round(error/count, 3))


def white(samples):
    host = dex = changed = 0
    for a, b in samples:
        x, y = min(a) > 188, min(b) > 188
        host += x
        dex += y
        changed += x != y
    return dict(host=host, dex=dex, xor=changed)


def item(host, dex, x, y, dx=0):
    patch = list(pixels(host, dex, (x-15, y-15, x+16, y+16), dx))
    # Detect a missing icon even in the pulsing gold selection highlight.
    bright = [max(b) > 50 for a, b in patch if max(a) >= 85]
    numbers = white(pixels(host, dex, (x+6, y+6, x+20, y+20), dx))
    return dict(**colors(patch), stack_ink=numbers, bright=len(bright),
                retained=round(sum(bright)/len(bright), 3) if bright else None)


def world(host, dex):
    # Correlate signed edges to flag mismatched camera poses before drawing
    # conclusions from a color difference. Exclude hands and crosshair.
    aa = bb = ab = 0

    def samples():
        nonlocal aa, bb, ab
        for y in range(56, 465, 4):
            for x in range(30, 1250, 4):
                if y >= 280 and x >= 520:
                    continue
                a, b = host(x, y), dex(x, y)
                u, v = sum(a)-sum(host(x+4, y)), sum(b)-sum(dex(x+4, y))
                aa += u*u
                bb += v*v
                ab += u*v
                yield a, b

    result = colors(samples())
    result["edge_similarity"] = round(ab/sqrt(aa*bb), 3) if aa and bb else None
    return result


def compare(host, dex, inventory=False, split=False, bottom=False):
    issues = []
    if inventory:
        # Register the side panel during its short entrance animation using
        # one offset for the whole grid. Never align individual icons.
        y = (389 if bottom else 29) if split else 223
        slots = ((24, y), (24, y+40), (24, y+80), (184, y), (184, y+40))
        dx = min(range(-4, 5), key=lambda shift: colors(
            pixels(host, dex, (10, y+25, 40, y+95), shift))["rgb_mae"])
        result = dict(panel_offset=dx)
    else:
        slots, dx = HOTBAR, 0
        labels = {k: white(pixels(host, dex, rect)) for k, rect in LABELS.items()}
        for name, ink in labels.items():
            # HP, XP etc. may change between runs. Flag missing glyphs only.
            if ink["host"] and not ink["dex"]:
                issues.append(f"missing {name} label")
        result = dict(labels=labels, world=world(host, dex),
                      weapon=colors(pixels(host, dex, (817, 358, 873, 421))),
                      shield=colors(pixels(host, dex, (250, 675, 338, 714))),
                      held=[item(host, dex, x, y) for x, y in HELD])
    result["slots"] = [item(host, dex, x, y, dx) for x, y in slots]
    for name, group in (("slot", result["slots"]), ("held", result.get("held", []))):
        for i, slot in enumerate(group, 1):
            if slot["bright"] >= 40 and slot["retained"] < .75:
                issues.append(f"{name} {i} lost icon coverage")
            if slot["stack_ink"]["xor"] >= 8:
                issues.append(f"{name} {i} stack changed")
    return dict(**result, review=issues)


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def report(host, dex, stage):
    inventory = stage in ("inventory", "p2_inventory")
    if not inventory and not re.fullmatch(r"walk_floor-[1-9][0-9]*", stage):
        raise ValueError("expected walk_floor-N, inventory or p2_inventory")
    windows = read(host/"result.json")
    identity = read(dex/"build.json")
    verdict = read(dex/"assessment.json")
    if (host.name != "host-"+windows["run"] or windows["result"] != "PASS"
            or windows["seed"] != identity["seed"]
            or windows["content_sha256"] != read(dex/"content.json")["content_sha256"]
            or identity["run"] != dex.name or verdict["run"] != dex.name
            or verdict["build"] != identity["build"]):
        raise ValueError("run, content or seed mismatch")
    name = f"new-{stage}.png"
    src, dst = host/"profile"/name, dex/(stage+".ppm")
    split = identity["scenario"] == "split"
    if inventory and (split != ("new-p2_inventory.png" in windows["captures"])
                      or (not split and stage == "p2_inventory")):
        raise ValueError("split layout mismatch")
    events = [e for e in verdict["events"] if e["result"] == "PASS" and e["run"] == dex.name]
    if sum(e["stage"] == "capture" and e["detail"] == stage for e in events) != 1:
        raise ValueError("missing or duplicated DEX capture")
    if not inventory:
        level = int(stage.split("-")[1])
        [reference] = [v for v in windows["phases"]["new"]["walk"] if v["level"] == level]
        rows = [dict(re.findall(r"(\w+)=(\d+)", e["detail"]))
                for e in events if e["stage"] == "walk_floor"]
        [row] = [v for v in rows if int(v["level"]) == level]
        if (int(row["mapseed"]) != reference["map_seed"]
                or int(row["tiles"]) != reference["tiles_fnv1a"]
                or {"barbarian": 0, "cleric": 5}.get(windows.get("expedition_class", "barbarian"))
                != int(row["class"])):
            raise ValueError("different floor or unsupported class pair")
    if sha256(src.read_bytes()).hexdigest() != windows["captures"][name]:
        raise ValueError("host frame digest mismatch")
    with Image.open(src) as a, Image.open(dst) as b:
        return dict(host=host.name, dex=dex.name, stage=stage, seed=identity["seed"],
                    dex_run_verdict=verdict["status"], dex_sha256=sha256(dst.read_bytes()).hexdigest(),
                    host_size=a.size, dex_size=b.size,
                    **compare(logical(a), logical(b), inventory, split, stage == "p2_inventory"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path)
    parser.add_argument("dex", type=Path)
    parser.add_argument("stage")
    args = parser.parse_args()
    try:
        result = report(args.host, args.dex, args.stage)
    except (KeyError, ValueError, OSError, TypeError) as exc:
        raise SystemExit(f"HUD comparison invalid  {exc}") from None
    print(json.dumps(result, indent=2))
    if result["review"]:
        raise SystemExit(1)
