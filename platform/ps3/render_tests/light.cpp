// Exercise both branches of the game code on deterministic tile maps.
#include "../light_falloff.hpp"
#include "../light_layers.hpp"
#include "../torch_rays.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

using Sint32 = int;
using Uint64 = std::uint64_t;
using real_t = double;
constexpr int MAXPLAYERS = 4, MAPLAYERS = 3, OBSTACLELAYER = 1, TRANSPARENT_TILE = 246;
constexpr int Width = 41, Height = 36, MaxRadius = 32;
struct vec4_t { float x, y, z, w; };
struct Map {
    int width = Width, height = Height;
    int tiles[Width * Height * MAPLAYERS];
} map;
std::array<std::vector<vec4_t>, MAXPLAYERS + 1> lightmaps;
struct light_t { vec4_t* tiles; int radius, x, y, index; };
alignas(16) static vec4_t tile[(2 * MaxRadius + 1) * (2 * MaxRadius + 1)];
static light_t* newLight(int, int, int, int radius) {
    static light_t light{tile, 0, 0, 0, 0};
    std::memset(tile, 0, (2 * radius + 1) * (2 * radius + 1) * sizeof(vec4_t));
    return &light;
}
extern int sgn(real_t);
namespace desktop {
#include "light_functions.inc"
}
#define BARONY_PS3
namespace console {
#include "light_functions.inc"
}

struct Source { int radius; float r, g, b, a, exponent; int shadows; };
static void reset(int density) {
    for (auto& layer : lightmaps) {
        layer.resize(Width * Height);
        for (int i = 0; i < Width * Height; ++i) {
            // A dropped zero contribution can change the sign of zero.
            layer[i] = {-0.f, float(i % 33 - 16) / 13.f, 0.f, float(i % 29) / 3.f};
        }
    }
    for (int i = 0; i < Width * Height; ++i) {
        int n = (i * 48611u + i * i * 985u + density * 223u) % 107;
        map.tiles[i * 3] = n % 33 ? 1 : 0;
        map.tiles[i * 3 + 1] = n < density ? 11 : n == 66 ? TRANSPARENT_TILE : 0;
        map.tiles[i * 3 + 2] = n % 47 ? 21 : 0;
    }
}

using Fn = decltype(&desktop::lightSphere);
static void invoke(Fn fn, const Source& s, int x, int y, int index) {
    fn(index, x, y, s.radius, s.r, s.g, s.b, s.a, s.exponent);
}
static int checked = 0;
static void compare(Source s, int x, int y, int index, int density, int blocker = -1) {
    const int count = (s.radius * 2 + 1) * (s.radius * 2 + 1);
    auto prepare = [&] {
        reset(density);
        if (blocker >= 0) map.tiles[MAPLAYERS * blocker + OBSTACLELAYER] = 11;
    };
    auto remove = [&](void (*destroy)(void*)) {
        // The fixture's normal light is static. Give the real destructor
        // a private copy of the contribution grid and its own light.
        auto* light = static_cast<light_t*>(std::malloc(sizeof(light_t)));
        auto* cells = static_cast<vec4_t*>(std::malloc(count * sizeof(vec4_t)));
        std::memcpy(cells, tile, count * sizeof(vec4_t));
        *light = {cells, s.radius, x, y, index};
        if (s.r == 0.f) {
            cells[0] = {-0.f, 0.f, -0.f, 0.f};
            const int offset = (x - s.radius) * Height + y - s.radius;
            if (offset >= 0 && offset < Width * Height) lightmaps[index][offset].x = -0.f;
        }
        destroy(light);
    };
    prepare();
    invoke(s.shadows ? desktop::lightSphereShadow : desktop::lightSphere, s, x, y, index);
    std::vector<vec4_t> expected(tile, tile + count);
    const auto layers = lightmaps;
    remove(desktop::lightDeconstructor);
    const auto removed = lightmaps;
    prepare();
    invoke(s.shadows ? console::lightSphereShadow : console::lightSphere, s, x, y, index);
    for (int c = -1; c <= MAXPLAYERS; ++c) {
        const auto* a = c < 0 ? expected.data() : layers[c].data();
        const auto* b = c < 0 ? tile : lightmaps[c].data();
        const int cells = c < 0 ? count : Width * Height;
        if (std::memcmp(a, b, cells * sizeof(vec4_t))) {
            std::fprintf(stderr, "FAIL light case=%d layer=%d x=%d y=%d radius=%d\n",
                         checked, c, x, y, s.radius);
            std::exit(2);
        }
    }
    remove(console::lightDeconstructor);
    for (int c = 0; c <= MAXPLAYERS; ++c) {
        if (std::memcmp(removed[c].data(), lightmaps[c].data(), Width * Height * sizeof(vec4_t))) {
            std::fprintf(stderr, "FAIL removal case=%d layer=%d x=%d y=%d radius=%d\n",
                         checked, c, x, y, s.radius);
            std::exit(2);
        }
    }
    ++checked;
}

// Host timing of the stamping code only. The real engine also allocates
// lights, removes previous stamps and updates entities.
static double measure(Fn shadow, Fn flat, const std::vector<Source>& lights, int density) {
    reset(density);
    using Clock = std::chrono::steady_clock;
    const int repeats = 8000 / int(lights.size()) + 1;
    const auto start = Clock::now();
    for (int j = 0; j < repeats; ++j) {
        for (auto& s : lights) {
            invoke(s.shadows ? shadow : flat, s, 15 + j % 9, 15 + j % 5, j % 3 == 0);
        }
    }
    const auto elapsed = std::chrono::duration<double, std::nano>(Clock::now() - start);
    return elapsed.count() / (repeats * lights.size());
}
static void benchmark(const std::vector<Source>& lights, int density) {
    std::array<double, 9> before, after;
    for (int i = 0; i < 9; ++i) {
        auto run = [&] { return measure(console::lightSphereShadow, console::lightSphere, lights, density); };
        if (i & 1) after[i] = run();
        before[i] = measure(desktop::lightSphereShadow, desktop::lightSphere, lights, density);
        if (!(i & 1)) after[i] = run();
    }
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    std::printf("lights=%zu density=%d desktop_ns=%.1f console_path_ns=%.1f saved=%.2f%%\n",
                lights.size(), density, before[4], after[4], 100 * (1 - after[4] / before[4]));
}

static bool checkLayers() {
    constexpr unsigned count = MAXPLAYERS + 1;
    struct alignas(16) Row {
        std::array<vec4_t, 2> cells;
        vec4_t* data() { return cells.data(); }
        vec4_t& operator[](unsigned i) { return cells[i]; }
    };
    struct alignas(16) Shifted {
        unsigned offset;
        std::array<vec4_t, 2> cells;
        vec4_t* data() { return cells.data(); }
    };
    Row rows[count]{};
    Shifted shifted[count]{};
    constexpr auto tiny = std::numeric_limits<float>::denorm_min();
    alignas(16) const vec4_t source{tiny, -tiny, 0.f, -0.f};
    namespace light = barony::render::light;
    if (!light::packed<count>(rows, &source) || light::packed<count>(shifted, &source) ||
        light::packed<count>(rows, shifted[0].data())) return false;
    for (auto& row : rows) row[1] = {-tiny, tiny + tiny, -0.f, -0.f};
    light::apply<count, false>(rows, 1, source);
    const vec4_t added{0.f, tiny, 0.f, -0.f};
    for (auto& row : rows) if (std::memcmp(&row[1], &added, sizeof(added))) return false;
    light::apply<count, true>(rows, 1, source);
    const vec4_t removed{-tiny, tiny + tiny, 0.f, 0.f};
    const vec4_t zero{};
    for (auto& row : rows) {
        if (std::memcmp(&row[1], &removed, sizeof(removed)) ||
            std::memcmp(&row[0], &zero, sizeof(zero))) return false;
    }
    return true;
}

int main(int argc, char**) {
    if (!checkLayers()) {
        std::fprintf(stderr, "FAIL packed light alignment or arithmetic\n");
        return 4;
    }
    // Each of the 169 candidate blockers against every origin. Include
    // zero falloff at the outer edge so a missed +0 changes a -0 layer.
    const Source torch{6, 1.f, 0.7f, 0.5f, 0.f, 0.5f, 1};
    for (int x = 12; x <= 24; ++x) for (int y = 11; y <= 23; ++y) {
        compare(torch, 18, 17, 0, 0, x * Height + y);
    }
    for (int x : {4, 5, 6, Width - 6, Width - 5}) {
        for (int y : {4, 5, 6, Height - 6, Height - 5}) {
            for (int density : {0, 9, 19, 70}) compare(torch, x, y, 3, density);
        }
    }
    // Cover every shared row, the first radius outside the table and
    // adjacent modded exponents. Repeat accesses to exercise both caches.
    for (int r = 1; r <= 10; ++r) {
        for (float e : {0.5f, 0.6f, 0.65f, 0.7f, 0.8f, 1.f, std::nextafter(0.7f, 1.f)}) {
            barony::render::LightFalloff attenuation(r, e);
            for (int d = 0; d <= 2 * r * r + 1; ++d) {
                const float dist = e == 1.f ? float(d) : powf(float(d), e);
                const float expected = std::min<float>(dist / r, 1.f);
                if (attenuation(d) != expected || attenuation(d) != expected) {
                    std::fprintf(stderr, "FAIL attenuation radius=%d exponent=%g distance=%d\n", r, e, d);
                    return 3;
                }
            }
        }
    }
    std::vector<Source> installed, tests;
    Source s{};
    while (std::scanf("%d %f %f %f %f %f %d", &s.radius, &s.r, &s.g, &s.b, &s.a,
                      &s.exponent, &s.shadows) == 7) {
        if (s.radius < 1 || s.radius > MaxRadius) return 1;
        installed.push_back(s);
    }
    tests = installed;
    for (int r : {1, 2, 5, 9, 16, 17, 22, MaxRadius}) {
        for (float e : {0.f, -1.f, 0.5f, 0.7f, 1.f, 1.2f}) {
            tests.push_back({r, -0.f, -0.7f, 1.1f, 0.25f, e, 1});
        }
    }
    for (auto source : tests) {
        for (int index : {0, 3}) for (int density : {0, 19, 70}) for (int shadow : {0, 1}) {
            source.shadows = shadow;
            for (auto xy : {std::pair{0, 0}, {40, 35}, {18, 17}, {-2, 16}, {16, 35}}) {
                compare(source, xy.first, xy.second, index, density);
            }
        }
    }
    std::printf("PASS lights=%zu synthetic=48 cases=%d\n", installed.size(), checked);
    if (argc > 1) {
        for (int density : {0, 19, 70}) benchmark(installed.empty() ? tests : installed, density);
    }
}
