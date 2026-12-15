"""Compare PS3 rotation reuse to the game's exact matrix operations."""
from pathlib import Path
import subprocess
import tempfile

FIXTURE = r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
using std::cos;
using std::sin;
unsigned rotations;
@math@
@cache@

template<bool billboard>
void check(float yaw, float pitch, float roll, unsigned index, unsigned expected) {
    const float n = float(index);
    const vec4_t pos{n * .125f, 1.f - n, n * -.25f, 0.f};
    const vec4_t focal{1.f, -.25f * n, 0.f, 0.f};
    const vec4_t scale{n + 1.f, 3.f - n, .25f, 0.f};
    mat4x4_t identity, t, m;
    translate_mat(&t, &identity, &pos);
    mat4x4_t cached = t;
    rotate_mat(&m, &t, yaw, &identity.y); t = m;
    if (!billboard) {
        rotate_mat(&m, &t, pitch, &identity.z); t = m;
        rotate_mat(&m, &t, roll, &identity.x); t = m;
    }
    rotations = 0;
    if (billboard) rotateWorldBasis<true>(cached, yaw);
    else rotateWorldBasis<false>(cached, yaw, pitch, roll);
    assert(rotations == expected);
    assert(!std::memcmp(&cached, &t, sizeof t));
    translate_mat(&m, &t, &focal);
    scale_mat(&t, &m, &scale);
    translate_mat(&m, &cached, &focal);
    scale_mat(&cached, &m, &scale);
    assert(!std::memcmp(&cached, &t, sizeof t));
}

int main() {
    check<false>(360.f, 360.f, 0.f, 1, 3);
    check<false>(360.f, 360.f, 0.f, 2, 0);
    check<false>(360.f, 360.f, -0.f, 3, 3);
    check<true>(0.f, 0.f, 0.f, 4, 1);
    check<true>(-0.f, 0.f, 0.f, 5, 1);
    check<true>(-0.f, 0.f, 0.f, 6, 0);
    for (unsigned i = 1; i <= 4096; ++i) {
        // Adjacent float yaws collide in the same slot. Pitch and roll
        // are also part of the key despite sharing the yaw bucket.
        const float yaw = 360.f + i / 32768.f;
        const float pitch = i * .625f;
        const float roll = i * -.125f;
        check<false>(yaw, pitch, roll, i, 3);
        check<true>(yaw, 0.f, 0.f, i, 1);
        check<false>(yaw, pitch, roll, i + 10, 0);
        check<true>(yaw, 0.f, 0.f, i + 11, 0);
        check<false>(yaw, -pitch, roll, i + 12, 3);
        check<false>(yaw, -pitch, -roll, i + 13, 3);
    }
    std::puts("PASS 24582 exact matrices, signed zero, collisions and repeated rotations");
}
"""


def fixture(root):
    header = (root / "src/main.hpp").read_text()
    source = (root / "src/opengl.cpp").read_text()
    math = next(s for s in header.splitlines() if s.startswith("#define PI ")) + "\n"
    math += header[header.index("typedef struct vec4 {"):header.index("} mat4x4_t;") + len("} mat4x4_t;")]
    math += source[source.index("vec4_t* add_vec4("):source.index("mat4x4_t* ortho(")]
    start = math.index("{", math.index("mat4x4_t* rotate_mat(")) + 1
    math = math[:start] + " ++rotations;" + math[start:]
    start = source.index("template<bool billboard>\nvoid rotateWorldBasis")
    cache = source[start:source.index("\n}", start) + 2]
    return FIXTURE.replace("@math@", math).replace("@cache@", cache)


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "test.cpp").write_text(fixture(root))
        for flags in (["-O2"], ["-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]):
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-ffp-contract=off",
                            *flags, "test.cpp", "-o", "test"], cwd=tmp, check=True)
            subprocess.run(["./test"], cwd=tmp, check=True)
