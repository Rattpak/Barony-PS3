"""Compare reused PS3 indicator pixels with cold desktop renders and check lifetimes."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <new>
#include <tuple>
#include <vector>
using Uint32 = uint32_t;
using Uint8 = uint8_t;
using real_t = double;
bool gamePaused, multiplayer, client_disconnected[1], failAlloc, failLock, failUpload;
unsigned ticks, created, live, uploads, textures;
uint64_t checksum = 1;
template<class T> struct ConsoleVariable {
    ConsoleVariable(const char*, T) {}
    bool operator*() const { return false; }
};
struct Format { int BytesPerPixel = 4; } format;
struct SDL_Surface {
    int w, h, pitch;
    Uint32* pixels;
    Format* format;
    bool locked;
};
SDL_Surface* SDL_CreateRGBSurface(int, int w, int h, int, Uint32, Uint32, Uint32, Uint32) {
    if (failAlloc) return nullptr;
    ++created;
    ++live;
    return new SDL_Surface{w, h, (w+3)*4, new Uint32[(w+3)*h]{}, &format, false};
}
int SDL_LockSurface(SDL_Surface* s) {
    assert(s && !s->locked);
    if (failLock) return -1;
    s->locked = true;
    return 0;
}
void SDL_UnlockSurface(SDL_Surface* s) { assert(s && s->locked); s->locked = false; }
void SDL_FreeSurface(SDL_Surface* s) {
    assert(live && s && !s->locked);
    delete[] s->pixels;
    delete s;
    --live;
}
void getColor(Uint32 c, Uint8* r, Uint8* g, Uint8* b, Uint8* a) {
    if (r) *r = c;
    if (g) *g = c >> 8;
    if (b) *b = c >> 16;
    if (a) *a = c >> 24;
}
Uint32 makeColor(Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    return r | (g<<8) | (b<<16) | (Uint32(a)<<24);
}
void putPixel(SDL_Surface* s, int x, int y, Uint32 color) {
    assert(s->locked && x>=0 && x<s->w && y>=0 && y<s->h);
    s->pixels[y*s->pitch/4+x] = color;
}
struct TempTexture {
    unsigned texid = 1;
    int w = 0, h = 0;
    TempTexture() { ++textures; }
    ~TempTexture() { --textures; }
    void load(SDL_Surface* s, bool, bool) {
        ++uploads;
#ifdef BARONY_PS3
        assert(!s->locked);
#endif
        if (failUpload) return;
        w = s->w;
        h = s->h;
    }
};
#include "indicator.inc"

using A = AOEIndicators_t;
int main() {
    const auto id = A::createIndicator(4, 65, 136, 1000);
    auto* a = A::getIndicator(id);
    for (int i = 0; i < 512; ++i) {
#ifndef BARONY_PS3
        // Start each reference frame with no previous image or cache.
        A::indicators.clear();
        a = A::getIndicator(A::createIndicator(4, 65, 136, 1000));
#endif
        a->cacheType = A::CACHE_RADIUS_MAGIC_GENERIC;
        a->castingTarget = i%7 == 0;
        a->arc = i%3 == 0 ? .55 : 0.0;
        a->indicatorColor = makeColor(197, 63, 250, (i*23)%256);
        a->radius = 4 + i%61;
        a->framesPerTick = 0;
        a->updateIndicator();
        auto* s = a->surfaceOld;
        assert(s && !s->locked && live == 1 && textures == 1);
        for (int y=0; y<s->h; ++y)
            for (int x=0; x<s->w; ++x)
                checksum = checksum*1000003 + s->pixels[y*s->pitch/4+x];
    }
    assert(uploads == 512);
#ifdef BARONY_PS3
    assert(created == 1 && A::surfaceCache.empty());
    a->updateIndicator();
    assert(uploads == 512);
    a->castingTarget = !a->castingTarget;
    a->updateIndicator();
    a->arc += .2;
    a->updateIndicator();
    a->gradient++;
    a->updateIndicator();
    assert(uploads == 515);
    a->radius++;
    failUpload = true;
    a->updateIndicator();
    assert(!a->texture && textures == 0);
    failUpload = false;
    a->updateIndicator();
    assert(uploads == 517 && a->texture && live == 1);
    a->size = 140;
    failAlloc = true;
    a->updateIndicator();
    failAlloc = false;
    failLock = true;
    a->updateIndicator();
    assert(live == 1 && a->surfaceOld->w == 136 && uploads == 517);
    assert(A::residentPixels == (136+3)*4*136);
    failLock = false;
    a->updateIndicator();
    assert(live == 1 && a->surfaceOld->w == 140 && uploads == 518);
    auto* b = A::getIndicator(A::createIndicator(4, 65, 140, 1));
    b->cacheType = a->cacheType;
    b->updateIndicator();
    assert(live == 2 && a->surfaceOld != b->surfaceOld);
    assert(A::residentPixels == 2*(140+3)*4*140);
    A::update();
    assert(live == 1 && textures == 1 && A::getSurface(id) == a->surfaceOld);
    assert(A::residentPixels == (140+3)*4*140);
#endif
    A::cleanup();
#ifdef BARONY_PS3_POOL_STATS
    assert(A::residentPixels == 0);
#endif
    assert(!live && !textures);
    std::printf("%llu\n", (unsigned long long)checksum);
}
"""


if __name__ == "__main__":
    src = Path(__file__).resolve().parents[3] / "src/magic"
    header = (src / "magic.hpp").read_text()
    impl = (src / "actmagic.cpp").read_text()
    code = header[header.index("struct AOEIndicators_t\n"):] + "\n"
    code += impl[impl.index("void AOEIndicators_t::cleanup()"):impl.index("Entity* createParticleAOEIndicator(")]
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "indicator.inc").write_text(code)
        results = []
        for defines in ([], ["-DBARONY_PS3", "-DBARONY_PS3_POOL_STATS"]):
            subprocess.run(["g++", "-std=c++17", "-O1", "-fsanitize=address,undefined",
                            "-fno-sanitize-recover=all", "-no-pie", *defines, "-x", "c++", "-", "-o", "check"],
                           input=FIXTURE, text=True, cwd=tmp, check=True)
            results.append(subprocess.check_output(["./check"], cwd=tmp, timeout=20))
        assert results[0] == results[1]
    print("PASS 512 matching indicator frames, one PS3 surface, upload retry, resize, expiration and cleanup")
