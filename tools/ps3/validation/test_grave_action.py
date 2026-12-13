"""Run the PS3 grave button guard with a delayed profile service and mock UI."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <cassert>
bool fadeout = false, gamePaused = false;
int multiplayer = 0, deletes = 0, result = 0;
int deleteSaveGame(int) { ++deletes; return result; }
struct Mode {
    bool saves = true;
    bool allowsSaves() const { return saves; }
} gameModeManager;
namespace barony::storage {
    bool pending = true;
    bool deathPending() { return pending; }
}
struct Widget {
    void (*tick)(Widget&) = nullptr;
    bool deleting = false;
    bool isToBeDeleted() const { return deleting; }
    void setTickCallback(void (*callback)(Widget&)) { tick = callback; }
    virtual void activate() = 0;
    void process() { if (tick) tick(*this); }
};
struct Button : Widget {
    int transitions = 0;
    void activate() override;
};
#include "guard.inc"
void Button::activate() { if (!fadeout && graveReady(*this)) ++transitions; }
int main() {
    using barony::storage::pending;
    Button restart;
    restart.activate();
    restart.activate();
    for (unsigned i = 0; i < 300; ++i) restart.process();
    assert(restart.tick && !restart.transitions && !deletes);
    pending = false;
    restart.process();
    restart.process();
    assert(!restart.tick && restart.transitions == 1 && deletes == 1);
    for (int c = 0; c < 3; ++c) {
        Button quit;
        pending = true;
        quit.activate();
        quit.deleting = c == 0;
        fadeout = c == 1;
        gamePaused = c == 2;
        pending = false;
        quit.process();
        assert(!quit.tick && !quit.transitions && deletes == 1);
        fadeout = gamePaused = false;
    }
    Button retry;
    result = -1;
    retry.activate();
    assert(!retry.transitions && deletes == 2);
    result = 0;
    retry.activate();
    assert(retry.transitions == 1 && deletes == 3);
    gameModeManager.saves = false;
    pending = true;
    Button unsaved;
    unsaved.activate();
    assert(!unsaved.tick && unsaved.transitions == 1 && deletes == 3);
}
"""


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    source = (root / "src/ui/MainMenu.cpp").read_text()
    begin = source.index("    static bool graveReady(Button& button) {")
    end = source.index("\n#endif", begin)
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp)
        (path / "guard.inc").write_text(source[begin:end])
        (path / "test.cpp").write_text(FIXTURE)
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "test.cpp", "-o", "test"], cwd=path, check=True)
        subprocess.run(["./test"], cwd=path, check=True, timeout=10)
    print("PASS early selection, cancellation, deletion retry and disabled saves")
