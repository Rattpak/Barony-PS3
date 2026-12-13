"""Exercise both PS3 grave exits without a blocking profile service or a delayed click."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <cassert>
#include <initializer_list>
int multiplayer = 0, retries = 0;
void deleteSaveOnDeath(int game) { assert(game == multiplayer); ++retries; }
struct Mode {
    bool saves = true;
    bool allowsSaves() const { return saves; }
} gameModeManager;
namespace barony::storage {
    bool pending = true;
    bool deathPending() { return pending; }
}
#include "guard.inc"
int main() {
    using barony::storage::pending;
    for (int game : {0, 1}) {
        multiplayer = game;
        retries = 0;
        gameModeManager.saves = true;
        pending = true;
        leaveGrave();
        assert(!retries);
        pending = false;
        leaveGrave();
        assert(retries == 1);
        gameModeManager.saves = false;
        leaveGrave();
        assert(retries == 1);
    }
}
"""


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    source = (root / "src/ui/MainMenu.cpp").read_text()
    assert source.count("leaveGrave();") == 2
    assert "graveReady(" not in source
    begin = source.index("    static void leaveGrave() {")
    end = source.index("\n#endif", begin)
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp)
        (path / "guard.inc").write_text(source[begin:end])
        (path / "test.cpp").write_text(FIXTURE)
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "test.cpp", "-o", "test"], cwd=path, check=True)
        subprocess.run(["./test"], cwd=path, check=True, timeout=10)
    print("PASS immediate grave exit, no duplicate work, async retry and disabled saves")
