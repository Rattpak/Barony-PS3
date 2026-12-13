// Host: c++ -O2 -std=c++17 enemy_bar.cpp $(pkg-config --cflags --libs SDL2_image)
// Pass the game's images/ui/HUD/enemybar directory.
#define SDL_MAIN_HANDLED
#include "../enemy_bar.hpp"
#include <SDL_image.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(t) do { if (!(t)) { std::fprintf(stderr, "FAIL line %d\n", __LINE__); std::abort(); } } while (0)

static SDL_Surface* surface(int w, int h) {
    return SDL_CreateRGBSurface(0, w, h, 32, 0xff, 0xff00, 0xff0000, 0xff000000);
}

static void compare(const std::string& path) {
    auto* file = IMG_Load(path.c_str());
    CHECK(file);
    auto* src = surface(file->w, file->h);
    CHECK(src && !SDL_BlitSurface(file, nullptr, src, nullptr));
    SDL_FreeSurface(file);
    auto* ref = surface(562, 44);
    auto* dst = surface(562, 44);
    CHECK(ref && dst);
    const int bytes = dst->pitch * dst->h;
    for (int w = 1; w <= 548; ++w) {
        SDL_Rect rect{6, 4, w, src->h};
        CHECK(!SDL_FillRect(ref, nullptr, 0x7fab2331));
        CHECK(!SDL_FillRect(dst, nullptr, 0x7fab2331));
        CHECK(barony::ui::fillBarRows(src, dst, rect));
        CHECK(!SDL_BlitScaled(src, nullptr, ref, &rect));
        CHECK(!std::memcmp(ref->pixels, dst->pixels, bytes));
    }
    auto bench = [&](bool fast) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 4000; ++i) {
            SDL_Rect rect{6, 4, i % 548 + 1, src->h};
            if (fast) CHECK(barony::ui::fillBarRows(src, dst, rect));
            else CHECK(!SDL_BlitScaled(src, nullptr, ref, &rect));
        }
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    const double baseline = bench(false), optimized = bench(true);
    std::printf("PASS %s 548 widths SDL %.2f ms rows %.2f ms\n", path.c_str(), baseline, optimized);
    SDL_Rect rect{6, 4, 400, src->h};
    CHECK(!SDL_SetSurfaceAlphaMod(src, 128));
    CHECK(!barony::ui::fillBarRows(src, dst, rect));
    CHECK(!SDL_SetSurfaceAlphaMod(src, 255));
    static_cast<Uint32*>(src->pixels)[15] ^= 1;
    CHECK(!barony::ui::fillBarRows(src, dst, rect));
    SDL_FreeSurface(src);
    SDL_FreeSurface(ref);
    SDL_FreeSurface(dst);
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string root = std::string(argv[1]) + "/HUD_EnemyHP_";
    compare(root + "DMG_Body_01.png");
    compare(root + "Fill_Body_00.png");
}
