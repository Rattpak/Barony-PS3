"""Validate the public RSX program headers and emit an aligned C++ include."""
import struct
import sys
from pathlib import Path


def program(directory, name, stage, insns, texcoords):
    code = (directory / f"{name}.{stage}po").read_bytes()
    if len(code) < 36 or code[:2] != (stage.upper() + "P").encode("ascii"):
        raise ValueError(f"invalid {name} header")
    count = struct.unpack_from(">H", code, 10)[0]
    offset = struct.unpack_from(">I", code, 20)[0]
    if count != insns or offset < 36 or offset % 16 or offset + 16 * count != len(code):
        raise ValueError(f"invalid {name} instruction count or extent")
    if stage == "v":
        expected = (0x309, 0xc005) if name == "lit" else (0x109, 0x4005)
        if name in ("mesh", "mesh_identity", "mesh_direct", "mesh_modulate"):
            expected = (0x9, 0x4005 if name == "mesh_modulate" else 0xc005)
            # Each instruction uses one c[] row in the unrelocated ARB program.
            rows = [struct.unpack_from(">I",code,i+4)[0] >> 12 & 0x3ff
                    for i in range(offset,len(code),16)]
            layout = {"mesh": [0,1,2,3,4,5,6,7,8,9,9,10,11,12],
                      "mesh_identity": [0,1,2,3,7,8,9,10,11,12],
                      "mesh_direct": [0,1,2,3,7,8,9,11],
                      "mesh_modulate": [0,1,2,3,7,8,9]}[name]
            if rows != layout:
                raise ValueError(f"{name} constant register layout mismatch")
        if struct.unpack_from(">II", code, 24) != expected:
            raise ValueError(f"expected position, color and texture coordinates in {name}")
    elif struct.unpack_from(">H", code, 28)[0] != texcoords:
        raise ValueError(f"invalid {name} texture coordinates")
    values = ",".join(map(str, code))
    return f"alignas(128) static const unsigned char {name}Program[] = {{{values}}};\n"


if __name__ == "__main__":
    directory = Path(sys.argv[1])
    code = (program(directory, "clip", "v", 3, 1)
            + program(directory, "mesh", "v", 14, 3)
            + program(directory, "mesh_identity", "v", 10, 3)
            + program(directory, "mesh_direct", "v", 8, 3)
            + program(directory, "mesh_modulate", "v", 7, 1)
            + program(directory, "lit", "v", 4, 3)
            + program(directory, "compose", "f", 3, 3)
            + program(directory, "solid", "f", 1, 0)
            + program(directory, "scene_solid", "f", 6, 0)
            + program(directory, "scene_modulate", "f", 7, 1)
            + program(directory, "scene_compose", "f", 8, 3)
            + program(directory, "modulate", "f", 2, 1))
    (directory / "barony_programs.h").write_text(code, encoding="ascii")
