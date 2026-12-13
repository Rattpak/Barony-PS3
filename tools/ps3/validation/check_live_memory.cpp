// g++ -std=c++17 -O2 -pthread check_live_memory.cpp -o /tmp/check_live_memory
#include "../../../src/engine/live_memory.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

// Minimal stand-ins use the same empty bases as the two PS3 classes.
class Entity : private barony::memory::LivePayload<Entity> {
    unsigned skills[60]{};
};
class Stat : private barony::memory::LivePayload<Stat> {
    unsigned values[32]{};
public:
    explicit Stat(bool fail = false) { if (fail) throw 1; }
};
static_assert(sizeof(Entity) == 60 * sizeof(unsigned));
static_assert(sizeof(Stat) == 32 * sizeof(unsigned));

int main() {
    using namespace barony::memory;
    assert(entityBytes() == 0 && statBytes() == 0);
    {
        Entity actor;
        auto copy = std::make_unique<Entity>(actor);
        std::vector<Entity> parts;
        for (unsigned n = 0; n < 64; ++n) {
            parts.push_back(actor);
            assert(entityBytes() == (n + 3) * sizeof(Entity));
        }
        *copy = actor;
        parts.clear();
        assert(entityBytes() == 2 * sizeof(Entity));
        Stat attributes;
        try { Stat broken(true); } catch (int) {}
        assert(statBytes() == sizeof(Stat));
        std::atomic<bool> ready{false}, done{false};
        std::thread loader([&] {
            Entity room[10];
            Stat client[2];
            ready.store(true);
            while (!done.load()) std::this_thread::yield();
        });
        while (!ready.load()) std::this_thread::yield();
        assert(entityBytes() == 12 * sizeof(Entity) && statBytes() == 3 * sizeof(Stat));
        done.store(true);
        loader.join();
        assert(entityBytes() == 2 * sizeof(Entity) && statBytes() == sizeof(Stat));
    }
    assert(entityBytes() == 0 && statBytes() == 0);
    constexpr unsigned count = 1000000;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    for (unsigned i = 0; i < count; ++i) { Entity temporary; }
    const auto elapsed = Clock::now() - start;
    assert(entityBytes() == 0);
    std::printf("PASS live payload copies, assignment, unwinding, loader and cleanup. "
                "Host %.2f ns per temporary (construct + destroy)\n",
                std::chrono::duration<double, std::nano>(elapsed).count() / count);
}
