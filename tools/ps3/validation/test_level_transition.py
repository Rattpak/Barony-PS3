"""Record the PS3 loading draw calls without needing a display or game data."""
from pathlib import Path
import subprocess
import tempfile


TEST = r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <set>
#include <string>
#include <thread>
using Uint8 = unsigned char;
using Uint32 = unsigned;
using real_t = double;
struct SDL_Rect { int x, y, w, h; };
static unsigned ms, flips, loadingticks, layers;
static int fill, fadealpha;
static bool initialized, loading, fadeout, mainloop = true;
namespace barony::platform { void setDeathCamera(bool value) { assert(!value); } }
static int screen;
static std::string scene;
static std::set<std::string> keys;
const auto owner = std::this_thread::get_id();
unsigned SDL_GetTicks() { return ms; }
unsigned makeColor(int, int, int, unsigned alpha) { return alpha; }
unsigned makeColorRGB(int, int, int) { return 255; }
struct Frame { static void guiInit() {} static void guiDestroy() {} };
void handleEvents() { ++loadingticks; }
void drawClearBuffers() { layers = 0; }
void GO_SwapBuffers(int) { assert(loading && layers == 7); ++flips; }
struct Language { static int get(int i) { assert(i == 709); return i; } };
static int opened, released;
unsigned selectBackground(unsigned next) { return next; }
void loadBackground(const char* name) {
    assert(std::this_thread::get_id()==owner && opened==released);
    ++opened;
    scene = name;
    keys.emplace(name);
}
void releaseBackground() { released=opened; }
void drawBackground(SDL_Rect view, unsigned alpha) {
    assert(opened > released && alpha && view.w==1280 && view.h==720 && layers==0);
    ++layers;
}
struct Image {
    std::string name;
    static Image* get(const char* path) {
        assert(std::this_thread::get_id() == owner);
        static Image image;
        keys.emplace(path);
        image.name = path;
        return &image;
    }
    void drawColor(const SDL_Rect* src, SDL_Rect dst, SDL_Rect view, unsigned alpha) {
        assert(alpha > 0 && view.w == 1280 && view.h == 720);
        assert(dst.x >= 0 && dst.y >= 0 && dst.x + dst.w <= view.w && dst.y + dst.h <= view.h);
        assert(name.find("backdrop") == std::string::npos);
        if (src) {
            assert(src->w == dst.w && src->h == dst.h && dst.w > 0 && dst.w <= 1062);
            if (dst.h == 36) fill = dst.w;
            else assert(dst.h == 60 && dst.w == fill);
        }
        ++layers;
    }
};
struct Text {
    static Text* get(int, const char*, unsigned, unsigned) { static Text label; return &label; }
    int getWidth() const { return 150; }
    int getHeight() const { return 36; }
    void drawColor(SDL_Rect, SDL_Rect, SDL_Rect, unsigned) { ++layers; }
};
#include "transition.inc"
int main() {
    presentLevelTransition(0);
    assert(!flips);
    initialized = true;
    presentLevelTransition(0);
    const auto first = scene;
    for (int step : {0, 20, 35, 60, 80, 95, 100}) {
        presentLevelTransition(step);
        assert(!loading && scene == first && fill == std::max(5, step) * 1062 / 100);
    }
    const auto before = keys.size();
    for (fadealpha = 255; fadealpha > 0; --fadealpha) {
        ms += 16;
        layers = 0;
        assert(drawLevelTransitionFade() && layers == 7 && keys.size() == before);
    }
    assert(!drawLevelTransitionFade());
    assert(opened == 1 && released == 1);
    loading = true;
    createLevelLoadScreen(5);
    assert(scene != first && loading && flips == 9);
    std::thread worker([] { updateLoadingScreen(55); });
    worker.join();
    assert(flips == 9);
    for (unsigned i = 0; i < 12; ++i) {
        ms += 80;
        doLoadingScreen();
        assert(loading && fill == 44 * 1062 / 100);
    }
    destroyLoadingScreen();
    assert(flips == 22 && loading && fill == 80 * 1062 / 100);
    assert(opened == 2 && released == 1);
    for (const auto& key : keys) std::puts(key.c_str());
}
"""


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    src = (root / "src/ui/LoadingScreen.cpp").read_text()
    # Compile the actual drawing code and the PS3 branches of the stock callbacks.
    keys = src[src.index("static constexpr const char* backdrops"):src.index("void createLoadingScreen(")]
    begin = src.index("namespace {", src.index("void createLoadingScreen("))
    code = keys + src[begin:src.index("\n#endif", begin)]
    for name in ("createLevelLoadScreen", "doLoadingScreen", "updateLoadingScreen", "destroyLoadingScreen"):
        start = src.index("void " + name + "(")
        end = src.index("\n#else" if name == "createLevelLoadScreen" else "\n#endif", start)
        code += "\n" + src[start:end] + "\n#endif\n}\n"
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        (out / "transition.inc").write_text(code)
        (out / "test.cpp").write_text(TEST)
        subprocess.run(["g++", "-std=c++17", "-pthread", "-DBARONY_PS3", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "test.cpp", "-o", "test"], cwd=out, check=True)
        result = subprocess.run(["./test"], cwd=out, capture_output=True, text=True, timeout=10)
        assert result.returncode == 0, result.stderr
        keys = result.stdout.splitlines()
        assert len(keys) == 23  # 2 backdrops, 3 frame pieces, 6 gas and 12 bubble frames
    print("PASS synchronous and worker map loads, progress, fade, 23 stock image keys")
