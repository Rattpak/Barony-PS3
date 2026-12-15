#include "tile_step.hpp"
#include <cmath>
#include <cstdio>
#include <random>

using barony::simulation::TileStep;

static bool original(double x, double y, double newX, double newY) {
    const int ox = static_cast<int>(x) >> 4;
    const int oy = static_cast<int>(y) >> 4;
    return ox != -1 && oy != -1 &&
        (ox != (static_cast<int>(newX) >> 4) || oy != (static_cast<int>(newY) >> 4));
}

int main() {
    unsigned cases = 0;
    auto check = [&](double x, double y, double newX, double newY) {
        ++cases;
        const TileStep before{x,y};
        if (before.crossed(newX,newY) == original(x,y,newX,newY)) return true;
        std::fprintf(stderr, "FAIL (%a,%a) -> (%a,%a)\n", x, y, newX, newY);
        return false;
    };
    for (int i = -64; i <= 4096; ++i) {
        const double lo = ::nextafter(double(i), -INFINITY);
        const double hi = ::nextafter(double(i), INFINITY);
        for (double edge : {lo, double(i), hi}) {
            if (!check(lo, 0, edge, 0) || !check(1, hi, 1, edge) ||
                !check(-1, lo, 1, edge) || !check(hi, -16, edge, 1) ||
                !check(lo, hi, lo, hi) || !check(hi, -0., edge, 0.)) return 1;
        }
    }
    std::mt19937 rng(713);
    std::uniform_real_distribution<double> pos(-100, 4200), step(-24, 24);
    for (unsigned i = 0; i < 100000; ++i) {
        const double x = pos(rng), y = pos(rng);
        if (!check(x, y, x + step(rng), y + step(rng))) return 1;
    }
    std::printf("PASS tile transitions=%u\n", cases);
}
