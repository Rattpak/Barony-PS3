#include "ui/cache.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>

using barony::ui::Pool;
using barony::ui::Entry;
namespace {
void check(bool good, int line) {
    if (good) return;
    std::printf("UI cache FAIL line %d\n", line);
#ifdef BARONY_FORMAT_PROBE
    throw line;
#else
    std::exit(1);
#endif
}
#define CHECK(ok) check((ok), __LINE__)

struct Item {
    Entry entry;
    unsigned releases = 0;
    unsigned last = 0;
    bool pixels = false;
    Pool* owner = nullptr;
    static void release(void* ptr) {
        auto& item = *static_cast<Item*>(ptr);
        CHECK(item.pixels);
        CHECK(!item.entry.resident());
        CHECK(item.owner->epoch() != item.last);
        item.pixels = false;
        ++item.releases;
    }
    bool ensure(Pool& pool, int w, int h) {
        owner = &pool;
        last = pool.epoch();
        if (pixels) {
            CHECK(entry.resident());
            pool.touch(entry);
        } else pixels = pool.admit(entry, this, release, w, h, 4 * w);
        return pixels;
    }
    void remove() {
        if (owner) owner->detach(entry);
        pixels = false;
    }
};

void ordering() {
    Pool pool{1024, 1024};
    Item a, b, c;
    auto* stable = &a;
    CHECK(a.ensure(pool, 16, 8) && b.ensure(pool, 16, 8));
    CHECK(!c.ensure(pool, 1, 1)); // no eviction of current borrows
    CHECK(a.pixels && b.pixels && pool.stats().denied == 1);
    pool.endFrame();
    CHECK(a.ensure(pool, 16, 8));
    CHECK(c.ensure(pool, 1, 1) && a.pixels && !b.pixels);
    CHECK(pool.stats().cpu == 516 && pool.stats().rsx == 576);
    CHECK(!pool.cold(b.entry));
    pool.endFrame();
    pool.endFrame();
    CHECK(pool.cold(b.entry));
    CHECK(b.ensure(pool, 17, 8)); // 544 bytes on CPU, 1024 with RSX pitch
    CHECK(!a.pixels && !c.pixels && b.pixels && pool.stats().reloads == 1);
    CHECK(!a.ensure(pool, 16, 8) && b.pixels);
    CHECK(!a.ensure(pool, 4097, 1) && b.pixels);
    pool.endFrame();
    CHECK(stable->ensure(pool, 16, 8) && a.releases == 1 && b.releases == 2);
    CHECK(pool.stats().residents == 1 && pool.stats().peakRsx == 1024);
    a.remove();
    a.remove();
    CHECK(pool.stats().residents == 0 && pool.stats().cpu == 0 && pool.stats().rsx == 0);
}

void transitions() {
    using barony::ui::MiB;
    Pool pool{4 * MiB, 8 * MiB};
    Item prompt, oldScreen, currentScreen;
    CHECK(prompt.ensure(pool, 16, 16) && oldScreen.ensure(pool, 1280, 720));
    pool.endFrame();
    CHECK(currentScreen.ensure(pool, 1280, 720));
    pool.endFrame();
    CHECK(prompt.pixels && !oldScreen.pixels && currentScreen.pixels);
    CHECK(pool.stats().evictions == 1 && pool.stats().denied == 0);
    CHECK(oldScreen.ensure(pool, 1280, 720));
    pool.endFrame();
    CHECK(prompt.pixels && oldScreen.pixels && !currentScreen.pixels);
    CHECK(pool.stats().reloads == 1 && pool.stats().evictions == 2);
    prompt.remove();
    oldScreen.remove();
    CHECK(!pool.stats().cpu && !pool.stats().rsx);
}

void churn() {
    constexpr unsigned frames = 108000;
    Pool pool{16 * 1024, 32 * 1024};
    std::array<Item, 128> items{};
    unsigned state = 0x89abcdef;
    for (unsigned frame = 0; frame < frames; ++frame) {
        for (int j = 0; j < 8; ++j) {
            state = state * 1664525u + 1013904223u;
            const auto i = (state >> 16) % items.size();
            if (!items[i].owner) pool.accountName(96);
            CHECK(items[i].ensure(pool, int(i % 29) + 1, 8 + int(i % 17)));
        }
        pool.endFrame();
        CHECK(pool.stats().cpu <= 32768 && pool.stats().rsx <= 32768);
    }
    for (auto& item : items) {
        item.remove();
        if (item.owner) pool.forgetName(96);
    }
    const auto& stats = pool.stats();
    CHECK(!stats.cpu && !stats.rsx && !stats.residents && !stats.names && !stats.denied);
    CHECK(stats.peakNames == 128 * 96 && stats.evictions && stats.reloads);
    std::printf("PASS UI cache frames=%u evictions=%u reloads=%u peak_cpu=%u peak_rsx=%u\n",
        frames, stats.evictions, stats.reloads, unsigned(stats.peakCpu), unsigned(stats.peakRsx));
}
} // namespace

int main() {
    ordering();
    transitions();
    churn();
    return 0;
}
