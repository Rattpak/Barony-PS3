"""Compare both implementations of the actual light functions on a host."""

import argparse
import json
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def parameters(path):
    if not path:
        return ""
    lights = json.loads(path.read_text(encoding="utf-8-sig"))["lights"]
    if not lights:
        raise ValueError("empty light list")
    rows = []
    for light in lights.values():
        values = (light["radius"], light["r"], light["g"], light["b"],
                  light.get("a", 0), light["falloff_exp"], int(light["shadows"]))
        rows.append(" ".join(map(str, values)) + "\n")
    return "".join(rows)


def run():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lights", type=Path, help="also test the user's local data/lights.json")
    parser.add_argument("--benchmark", action="store_true", help="time optimized host builds")
    args = parser.parse_args()
    data = parameters(args.lights)
    light = (ROOT / "src/light.cpp").read_text(encoding="utf-8")
    start = light.index("light_t* lightSphereShadow(")
    end = light.index('#include "rapidjson/document.h"', start)
    objects = (ROOT / "src/objects.cpp").read_text(encoding="utf-8")
    remove = objects.index("void lightDeconstructor(void* data)")
    cleanup = objects[remove:objects.index("\n/*---", remove)]
    main = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    sign = main.index("int sgn(real_t x)")
    sign_end = main.index("\n}", sign) + 2

    # Compile the real game functions twice against the synthetic map.
    # Keep sgn in its own translation unit, just like the game.
    with tempfile.TemporaryDirectory(prefix="barony-light-") as tmp:
        out = Path(tmp)
        (out / "light_functions.inc").write_text(light[start:end] + cleanup, encoding="utf-8")
        (out / "sign.cpp").write_text("using real_t=double;\n" + main[sign:sign_end], encoding="utf-8")
        flags = ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", tmp,
                 str(HERE / "light.cpp"), str(out / "sign.cpp"), "-o", str(out / "check")]
        for mode in (["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"],
                     ["-O2", "-DNDEBUG"]):
            subprocess.run(flags + mode, check=True)
            args_for_check = [str(out / "check")]
            if args.benchmark and "-O2" in mode:
                args_for_check.append("--benchmark")
            subprocess.run(args_for_check, input=data, text=True, check=True)


if __name__ == "__main__":
    run()
