"""Compare the engine's new C++ asset readers against the checked-out game tables."""
from pathlib import Path
import subprocess
import sys

import readers


def main(exe, root):
    source = readers.source_contract(Path(__file__).resolve().parents[3] / "src")
    def entries(filename):
        return readers.list_entries((root / filename).read_bytes())

    tiles = entries("images/tiles.txt")
    sprites = entries("images/sprites.txt")
    models = entries("models/models.txt")
    lines = [f"C {len(tiles)} {len(sprites)}"]
    lines.extend(f"T {i} {kind}" for i, kind in source["sprites"].items())
    lines.extend(f"M {checksum} maps/{name}" for name, checksum in source["maps"].items())
    lines.extend(f"V 0 {name}" for name in models)
    result = subprocess.run([exe, root], input="\n".join(lines) + "\n",
                            text=True, stdout=subprocess.PIPE, check=True)
    print(result.stdout, end="")
    if f"maps={len(source['maps'])} " not in result.stdout or f"model_slots={len(models)}\n" not in result.stdout:
        raise RuntimeError("incomplete inventory")


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
