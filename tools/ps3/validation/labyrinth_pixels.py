"""Compare every RGB byte in two PS3 captures. Exit 0 equal, 1 different, 2 invalid.

Pass two P6 files from gpu::capture, two RGB8 PNGs (requires Pillow), or a mix.
For two fixed Labyrinth run directories, also check the recorded scene and tick.
Matching metadata alone cannot prove identical simulation or interpolation state.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import sys


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read_pixels(path):
    data = path.read_bytes()
    header = re.match(rb"P6\n([1-9]\d{0,3}) ([1-9]\d{0,3})\n255\n", data)
    if header:
        w, h = map(int, header.groups())
        pixels = data[header.end():]  # The first channel may itself be whitespace.
    elif data.startswith(b"\x89PNG\r\n\x1a\n"):
        from PIL import Image
        require(data[24:26] == b"\x08\x02" and data.endswith(b"IEND\xaeB\x60\x82"),
                f"{path}: expected complete RGB8 PNG")
        with Image.open(io.BytesIO(data)) as image:
            require(image.mode == "RGB" and "transparency" not in image.info
                    and image.n_frames == 1, f"{path}: expected single opaque RGB frame")
            image.verify()
        with Image.open(io.BytesIO(data)) as image:
            w, h = image.size
            pixels = image.tobytes()
    else:
        raise ValueError(f"{path}: expected PS3 P6 or RGB8 PNG")
    require(len(pixels) == w*h*3, f"{path}: wrong RGB data length")
    return (w, h), pixels


def run_context(path):
    report = json.loads((path / "assessment.json").read_text(encoding="utf-8-sig"))
    marker = (path / "labyrinth-probe.txt").read_text().split()
    require(len(marker) == 6 and marker[0] == "fixed" and marker[-1] == "1",
            f"{path}: expected fixed Labyrinth replay with capture enabled")
    require(report["environment"] == "DEX" and report["scenario"] == "walk"
            and report["status"] == "PASS" and not report["errors"],
            f"{path}: expected successful DEX walk")
    events = report["events"]
    reload, = (e for e in events if e["stage"] == "probe_reload")
    view, = (e for e in events if e["stage"] == "progress" and
             e["detail"].startswith("event=view "))
    capture, = (e for e in events if e["stage"] == "capture" and e["detail"] == "labyrinth")
    for e in (reload, view, capture):
        require(e["result"] == "PASS" and all(e[k] == report[k] for k in
                ("run", "build", "scenario")), f"{path}: mismatched replay event")
    require(reload["tick"] < view["tick"] <= capture["tick"], f"{path}: invalid replay ticks")
    ctx = dict(reload_tick=reload["tick"], capture_tick=capture["tick"])
    for event, keys in ((reload, "key mapseed level w h tiles hp class inv weapon"),
                        (view, "x y z yaw pitch")):
        fields = dict(item.split("=") for item in event["detail"].split())
        ctx.update((k, fields[k]) for k in keys.split())
    require(ctx["level"] == "11", f"{path}: expected level 11")
    return ctx


def differences(width, a, b):
    if a == b:
        return dict(changed_pixels=0, changed_channels=0)
    count = channels = 0
    left = width
    right = 0
    first = None
    for i, (p, q) in enumerate(zip(struct.iter_unpack("BBB", a), struct.iter_unpack("BBB", b))):
        if p == q:
            continue
        y, x = divmod(i, width)
        if first is None:
            first = dict(x=x, y=y, reference=p, candidate=q)
        count += 1
        channels += (p[0] != q[0]) + (p[1] != q[1]) + (p[2] != q[2])
        left, right = min(left, x), max(right, x)
    return dict(changed_pixels=count, changed_channels=channels, first_difference=first,
                bounds_inclusive_xyxy=[left, first["y"], right, y])


def compare(reference, candidate):
    require(reference.is_dir() == candidate.is_dir(), "pass two files or two run folders")
    result = {}
    if reference.is_dir():
        base, test = run_context(reference), run_context(candidate)
        result["reference_context"] = base
        result["context_mismatches"] = {k: [v, test[k]] for k, v in base.items() if test[k] != v}
        reference, candidate = reference / "labyrinth.ppm", candidate / "labyrinth.ppm"
    (w, h), a = read_pixels(reference)
    (cw, ch), b = read_pixels(candidate)
    for name, path, size, rgb in (("reference", reference, (w, h), a),
                                  ("candidate", candidate, (cw, ch), b)):
        result[name] = dict(path=str(path), dimensions=size, rgb_sha256=hashlib.sha256(rgb).hexdigest())
    same_size = (w, h) == (cw, ch)
    if same_size:
        result.update(differences(w, a, b))
    result["pixels_identical"] = same_size and a == b
    result["passed"] = result["pixels_identical"] and not result.get("context_mismatches")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    try:
        report = compare(args.reference, args.candidate)
    except (OSError, ImportError, ValueError, KeyError, TypeError, SyntaxError) as e:
        print(f"Invalid comparison: {e}", file=sys.stderr)
        return 2
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
