"""Compare PS3 minimap pixels, field interaction and icon clipping with desktop."""

from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>
#include "platform/ps3/ui/input_pass.hpp"
using Uint8 = uint8_t;
using Sint8 = int8_t;
using Uint32 = uint32_t;
using real_t = double;
constexpr int MINIMAP_MAX_DIMENSION = 512, MAPLAYERS = 3, OBSTACLELAYER = 1, TICKS_PER_SECOND = 50;
struct Map { unsigned width = 48, height = 48; int tiles[512*512*3]{}; } map;
Sint8 minimap[512][512]{};
std::unordered_set<int> customWalls;
int minimapTransparencyBackground = 70, minimapTransparencyForeground = 20;
Uint32 ticks = 501;
struct Highlight { Uint32 ticks; };
std::map<int, Highlight> minimapHighlights;
struct Entity { void (*behavior)(); double x, y; };
std::vector<Entity*> entityPointsOfInterest;
void actLadder() {}
void actPortal() {}
int clientnum;
struct Compendium_t {
    static constexpr int CPDM_DAED_EXIT_REVEALS = 1;
    struct Events_t { static void eventUpdateWorld(int, int, const char*, int) {} };
};
constexpr Uint32 makeColor(Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    return (Uint32(a)<<24) | (Uint32(b)<<16) | (Uint32(g)<<8) | r;
}
void getColor(Uint32 c, Uint8* r, Uint8* g, Uint8* b, Uint8* a) {
    *r = c; *g = c >> 8; *b = c >> 16; *a = c >> 24;
}
// Leave padding on every row to check pitch handling independently of SDL.
struct Format { int BytesPerPixel = 4; } format;
struct SDL_Surface { int w, h, pitch; void* pixels; int locks; Format* format; };
unsigned allocations = 0;
bool failConversion = false;
SDL_Surface* SDL_CreateRGBSurface(int, int w, int h, int, Uint32, Uint32, Uint32, Uint32) {
    ++allocations;
    return new SDL_Surface{w, h, 4*(w+4), new Uint32[(w+4)*h]{}, 0, &format};
}
void SDL_FreeSurface(SDL_Surface* s) {
    assert(!s->locks);
    delete[] static_cast<Uint32*>(s->pixels);
    delete s;
}
int SDL_LockSurface(SDL_Surface* s) { ++s->locks; return 0; }
void SDL_UnlockSurface(SDL_Surface* s) { assert(--s->locks >= 0); }
void putPixel(SDL_Surface* s, int x, int y, Uint32 color) {
    static_cast<Uint32*>(s->pixels)[y * (s->pitch/4) + x] = color;
}
struct TempTexture {
    int w = 0, h = 0, uploads = 0;
    std::vector<Uint32> pixels;
    void load(SDL_Surface* s, bool, bool) {
        if (failConversion) return;
        w = s->w; h = s->h;
        ++uploads;
        pixels.resize(w*h);
        for (int y = 0; y < h; ++y)
            std::memcpy(&pixels[w*y], static_cast<Uint8*>(s->pixels) + y*s->pitch, w*4);
    }
};
TempTexture* minimapTextures[3]{};
SDL_Surface* minimapSurfaces[3]{};
struct SDL_Rect { int x, y, w, h; };
struct Image { int getWidth() { return 64; } int getHeight() { return 64; } };
struct Icon { SDL_Rect section, pos; bool tiled; };
using Sint32 = int32_t;
enum { SDLK_RETURN, SDLK_KP_ENTER, SDLK_ESCAPE, SDL_BUTTON_LEFT = 0, MAXPLAYERS = 2 };
constexpr int xres = 640, yres = 360;
struct Frame { static constexpr int virtualScreenX = xres, virtualScreenY = yres; };
struct Input { inline static bool keys[3]{}; };
struct Inputs {
    enum { OX, OY };
    struct Mouse { bool draw_cursor; } cursor[2]{};
    int reads = 0;
    int getMouse(int, int) { ++reads; return 8; }
    int getPlayerIDAllowedKeyboard() { return 0; }
    Mouse* getVirtualMouse(int owner) { return &cursor[owner]; }
} inputs;
bool intro = false, gamePaused = false, mousestatus[1]{};
int inputstr = 1;
unsigned SDL_GetTicks() { return 777; }
bool rectContainsPoint(SDL_Rect r, int x, int y) {
    return x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h;
}
struct Widget {
    struct result_t { const char* tooltip; bool highlighted; Uint32 highlightTime; bool entered; };
    bool dirty = false, activated, editable, disabled, highlighted;
    Uint32 highlightTime = 100;
    int text = 1, owner = 1, updates = 0, builds = 0;
    std::string tooltip = "hover";
    SDL_Rect size{0, 0, 16, 16};
    void process() { ++updates; }
    void buildCache() { ++builds; }
    void deactivate() { activated = false; }
    void activate() { activated = true; }
};
namespace stock {
#include "hud.inc"
}
namespace ppu {
#define BARONY_PS3
#include "hud.inc"
}
template<class Field> auto fieldState(int bits) {
    Field field{};
    field.activated = bits & 1;
    field.editable = bits & 2;
    field.disabled = bits & 4;
    field.highlighted = bits & 8;
    field.dirty = bits & 16;
    field.size.x = bits & 32 ? 64 : 0;
    inputs.cursor[1].draw_cursor = bits & 64;
    inputs.cursor[0].draw_cursor = !inputs.cursor[1].draw_cursor;
    gamePaused = bits & 128;
    mousestatus[0] = bits & 256;
    Input::keys[SDLK_RETURN] = bits & 512;
    Input::keys[SDLK_ESCAPE] = bits & 1024;
    inputstr = bits & 2048 ? 1 : 2;
    inputs.reads = 0;
    auto r = field.process({0,0,32,32}, {}, !(bits & 4096));
    return std::make_tuple(r.highlightTime, r.highlighted, r.entered, bool(r.tooltip),
        field.highlightTime, field.highlighted, field.activated, field.updates, field.builds, mousestatus[0]);
}
void compare(int player = 1) {
    auto before = minimapHighlights;
    stock::render(0);
    minimapHighlights = before;
    ppu::render(player);
    assert(minimapTextures[0]->pixels == minimapTextures[player]->pixels);
}
int main() {
    {
        barony::ui::InputPass pass(SDL_GetTicks());
        for (int bits = 0; bits < 8192; ++bits) {
            auto expected = fieldState<stock::Field>(bits);
            assert(expected == fieldState<ppu::Field>(bits));
            if (bits == 0) assert(!inputs.reads);
        }
        barony::ui::InputPass menu(0);
        assert(!barony::ui::InputPass::time);
    }
    assert(!barony::ui::InputPass::time);
    std::mt19937 gen(456);
    for (auto& row : minimap) for (auto& p : row) p = gen()%7 - 1;
    minimap[0][0] = 1;
    compare();
    auto& texture = *minimapTextures[1];
    auto initial = allocations;
    for (int i = 0; i < 120; ++i) ppu::render(1);
    assert(allocations == initial && texture.uploads == 1);
    customWalls.insert(0);
    compare(); compare();
    assert(texture.uploads == 2);
    minimapTransparencyForeground = 90;
    compare();
    assert(texture.uploads == 3);
    for (auto w : {47, 48, 40}) for (auto h : {48, 45, 32}) {
        map.width = w; map.height = h;
        compare();
    }
    compare(2);
    assert(minimapSurfaces[1] != minimapSurfaces[2]);
    map.width = map.height = 48;
    minimapHighlights[0] = {ticks};
    compare();
    ticks += 80;
    compare();
    assert(minimapHighlights.empty());
    minimap[0][0] = 0;
    failConversion = true;
    ppu::render(1);
    failConversion = false;
    assert(!texture.w);
    compare();
    map.width = map.height = MINIMAP_MAX_DIMENSION;
    compare();
    for (int player = 0; player < 3; ++player) {
        SDL_FreeSurface(minimapSurfaces[player]);
        delete minimapTextures[player];
    }
    Image image;
    auto n = [&]() { return int(gen()%128); };
    for (int i = 0; i < 250000; ++i) {
        SDL_Rect frame{n(), n(), n()+1, n()+1}, scroll{n()/4, n()/4, 0, 0};
        Icon icon{{n()/2, n()/2, n(), n()}, {n()-40, n()-40, n(), n()}, gen()%4 == 0};
        if (i%20 == 0) icon.pos.w = icon.pos.h = 0;
        if (i%10 == 0) icon.section = {0, 0, 0, 0};
        auto a = stock::clip(frame, scroll, &image, &icon);
        auto b = ppu::clip(frame, scroll, &image, &icon);
        assert(a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h);
    }
    std::puts("Matched minimap updates, 8192 field states and 250000 HUD rectangles");
}
"""


def extract(root):
    src = (root / "src/interface/drawminimap.cpp").read_text()
    start = src.index("#ifdef BARONY_PS3\n\t// Retain one square surface")
    surface = src[start:src.index("std::vector<Entity*> entityPointsOfInterest", start)]
    start = src.index("const int xmin =", start)
    pixels = src[start:src.index("auto tex = minimapTextures[player];", start)]
    # Always upload the stock reference. Its comparison is over SDL surface
    # objects, not their pixels, and could read past the object in this mock.
    pixels = pixels.replace("memcmp(m1, m2, size2)", "true")
    src = (root / "src/ui/Frame.cpp").read_text()
    start = src.index("SDL_Rect pos;", src.index("void Frame::drawImage("))
    clip = src[start:src.index("if ( getOpacity() < 100.0 )", start)]
    src = (root / "src/ui/Field.cpp").read_text()
    start = src.index("Field::result_t Field::process(")
    process = src[start:src.index("void Field::setText(", start)]
    return ("struct Field : Widget { result_t process(SDL_Rect, SDL_Rect, bool); };\n"
            f"{process}\nvoid render(int player) {{\n"
            "const int mapGCD = std::max(map.width, map.height);\n"
            f"{surface}\n{pixels}\n}}\n"
            "SDL_Rect clip(SDL_Rect _size, SDL_Rect scroll, Image* actualImage, Icon* image) {\n"
            + clip.replace("return;", "return {};") + "return src;\n}\n")


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "hud.inc").write_text(extract(root))
        Path(tmp, "test.cpp").write_text(FIXTURE)
        for flags in (["-O2"], ["-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]):
            subprocess.run(["g++", "-I", str(root), "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
                            *flags, "test.cpp", "-o", "probe"], cwd=tmp, check=True)
            subprocess.run(["./probe"], cwd=tmp, check=True)
