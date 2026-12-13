"""Check both synthetic P6 files from the Debug GPU fixture."""
from pathlib import Path
import sys


def load(path):
    with path.open("rb") as image:
        if image.readline() != b"P6\n":
            raise ValueError(f"{path.name} invalid format")
        w, h = map(int, image.readline().split())
        if image.readline() != b"255\n" or not (0 < w <= 1920 and 0 < h <= 1080):
            raise ValueError(f"{path.name} invalid dimensions or channel range")
        image_bytes = image.read(w * h * 3 + 1)
        if len(image_bytes) != w * h * 3:
            raise ValueError(f"{path.name} truncated or extra bytes")
        return w, h, image_bytes


def verify(directory):
    w, h, data = load(directory / "gpu_target.ppm")
    if (w, h) != (127, 111):
        raise ValueError("wrong target dimensions")
    for y in range(h):
        row = data[3*y*w:3*(y+1)*w]
        if min(row[:360]) < 62 or max(row[:360]) > 66 or any(row[360:]):
            raise ValueError(f"target blend output or pitch mismatch at row {y}")

    w, h, data = load(directory / "gpu_display.ppm")
    if w < 640 or h < 480:
        raise ValueError("wrong display dimensions")
    bg, green, white = bytes.fromhex("101820"), bytes.fromhex("50d89c"), bytes.fromhex("ffffff")
    for y in range(h):
        row = data[3*y*w:3*(y+1)*w]
        bar = ((y - y % 17) * 0x010203 & 0xffffff).to_bytes(3, "big")
        if row[:24] != 8 * bar:
            raise ValueError(f"display strip mismatch at row {y}")
        end = 48
        if 48 <= y < 76:
            end += 12 * 24
        elif 80 <= y < 108:
            end += 10 * 24
        elif 128 <= y < 156:
            end += 12 * 24
        if row[24:144] != bg * 40 or row[end*3:] != bg * (w - end):
            raise ValueError(f"display background mismatch at row {y}")

    # Test independent glyphs from each line, including all varying digits.
    for x, y, rows, color in [
        (48, 48, [30,17,17,30,17,17,30], green),
        (48, 80, [16,16,16,16,16,16,31], green),
        (48, 128, [31,16,16,30,16,16,16], white),
        (264, 128, [4,12,4,4,4,4,14], white),
        (288, 128, [14,17,1,2,4,8,31], white),
        (312, 128, [30,1,1,14,1,1,30], white),
    ]:
        for dy in range(28):
            for dx in range(20):
                expected = color if rows[dy // 4] & (16 >> (dx // 4)) else bg
                offset = 3 * ((y + dy) * w + x + dx)
                if data[offset:offset+3] != expected:
                    raise ValueError(f"glyph mismatch at {x+dx},{y+dy}")
    print(f"PASS target 127x111, display {w}x{h}, pitch, row order, overlay and counter")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("expected a private Debug gpu run directory")
    try:
        verify(Path(sys.argv[1]))
    except (OSError, ValueError) as error:
        raise SystemExit(f"FAIL {error}") from None
