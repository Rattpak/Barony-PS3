"""Count private desktop reference asset bytes without exporting asset data."""

from argparse import ArgumentParser
from collections import Counter
import json
from pathlib import Path
import re
import struct


def under(root: Path, name: str) -> Path:
    path = (root / name).resolve(strict=True)
    if not path.is_relative_to(root):
        raise ValueError("file is outside the private reference inventory")
    return path


def dimensions(path: Path) -> tuple[int, int]:
    with path.open("rb") as image:
        header = image.read(24)
    if header[:16] != b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR":
        raise ValueError("expected PNG IHDR")
    return struct.unpack(">II", header[16:])


def images(files: list[Path]) -> dict:
    unique = {file: dimensions(file) for file in set(files)}
    costs = {file: w * h * 4 for file, (w, h) in unique.items()}
    rsx = {file: ((w * 4 + 63) & ~63) * h for file, (w, h) in unique.items()}
    return {
        "entries": len(files),
        "distinct_paths": len(unique),
        "rgba8_bytes": sum(costs[file] for file in files),
        "distinct_rgba8_bytes": sum(costs.values()),
        "rsx_pitch_bytes": sum(rsx[file] for file in files),
        "distinct_rsx_pitch_bytes": sum(rsx.values()),
        "largest_rgba8_bytes": max(costs.values()),
        "sizes": dict(sorted(Counter("%dx%d" % unique[file] for file in files).items())),
    }


def model_bytes(path: Path, count: int) -> dict:
    faces = []
    with path.open("rb") as cache:
        if cache.read(12) != b"BARONYv5.0.2":
            raise ValueError("expected desktop reference cache")
        for _ in range(count):
            n, = struct.unpack("<Q", cache.read(8))
            if n > (1 << 17) or n % 2:
                raise ValueError("invalid desktop face count")
            faces.append(n)
            cache.seek(104 * n, 1)
        if cache.tell() != path.stat().st_size:
            raise ValueError("unexpected desktop cache length")
    return {
        "slots": count, "max_triangles": max(faces), "triangles": sum(faces),
        "cache_file_bytes": path.stat().st_size,
        "desktop_cpu_face_bytes": sum(faces) * 104,
        "desktop_float_arrays_bytes": sum(faces) * 108,
        "desktop_peak_upload_scratch_bytes": max(faces) * 108,
        "ps3_quad_bytes": sum(faces) * 8,
        "palette_bytes": count * 768,
    }


def profile(run: str) -> dict:
    root = Path("out/ps3/host/content").resolve(strict=True)
    runs = Path("out/ps3/runs").resolve(strict=True)
    folder = under(runs, run)
    report = {}
    for kind in ("sprites", "tiles"):
        lines = under(root, f"images/{kind}.txt").read_text().splitlines()
        report[kind] = images([under(root, line) for line in lines])
    item_data = json.loads(under(root, "items/items.json").read_text(encoding="utf-8"),
                           object_pairs_hook=lambda v: dict(reversed(v)))
    report["item_icons"] = images([under(root, path) for item in item_data["items"].values()
                                   for path in item["item_images"]])
    groups = under(root, "images/animated.txt").read_text().splitlines()
    indices = {int(id_) for group in groups for id_ in group.split()}
    if min(indices) < 0 or max(indices) >= report["tiles"]["entries"]:
        raise ValueError("animation contains an absent tile index")
    report["animation"] = {"groups": len(groups), "unique_frames": len(indices)}
    for event in ("new", "reload"):
        text = under(folder, event + ".log").read_text(errors="replace").replace("\\", "/")
        files = re.findall(r"loading image '([^'\n]+)'", text)
        # Keep only paths under the staged host tree. Logs are never allowed
        # to point the profiler at arbitrary files.
        report[event] = images([under(root, path) for path in files])
    count = len(under(root, "models/models.txt").read_text().splitlines())
    for theme in ("merry", "scarony"):
        report[theme] = model_bytes(under(root, f"themes/{theme}/models.cache"), count)
    return report


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("run", help="private host run ID under out/ps3/runs")
    print(json.dumps(profile(parser.parse_args().run), indent=2))
