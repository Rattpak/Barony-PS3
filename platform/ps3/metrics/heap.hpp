#pragma once

#if !defined(NDEBUG) && (defined(__PPU__) || defined(BARONY_HEAP_TEST))
#include <atomic>
#include <cstdint>
#include <cstring>
#ifdef __PPU__
#include <malloc.h>
#endif

namespace barony::metrics {
namespace heap {
// Newlib's mallinfo() holds __malloc_lock while walking the free bins.
// Never call it from the allocation failure handler. A reentrant probe,
// including one made by the sink, must return without taking another lock.
inline std::atomic_flag active = ATOMIC_FLAG_INIT;
struct Guard {
    ~Guard() { active.clear(std::memory_order_release); }
};

// No printf, containers, locale setup or dynamic allocation on this path.
struct Line {
    char data[160]{};
    unsigned length = 0;
    void append(const char* s) {
        while (*s) data[length++] = *s++;
    }
    void field(std::uint32_t value) {
        data[length++] = ' ';
        char digits[10];
        unsigned used = 0;
        do {
            digits[used++] = char('0' + value % 10);
            value /= 10;
        } while (value);
        while (used) data[length++] = digits[--used];
    }
};
static_assert(sizeof("BNY_HEAP 1  \n") + 16 + 10 + 7 * 11 < sizeof(Line::data));

template<class Read>
inline void sample(const char* run, const char* stage, std::uint32_t tick,
        std::uint32_t available, void (*emit)(const char*), Read read) {
    if (!run || !stage || !emit || (std::strcmp(stage, "progress") &&
            std::strcmp(stage, "menuMemory") && std::strcmp(stage, "settings") &&
            std::strcmp(stage, "mounts") && std::strcmp(stage, "engine") &&
            std::strcmp(stage, "game") && std::strcmp(stage, "memory"))) return;
    for (unsigned i = 0; i < 16; ++i) {
        const char c = run[i];
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) return;
    }
    if (run[16] || active.test_and_set(std::memory_order_acquire)) return;
    Guard guard;
    const auto m = read();
    Line line;
    line.append("BNY_HEAP 1 ");
    line.append(run);
    line.append(" ");
    line.append(stage);
    line.field(tick);
    line.field(available);
    line.field(m.arena);
    line.field(m.uordblks);
    line.field(m.fordblks);
    line.field(m.ordblks);
    line.field(m.keepcost);
    line.append("\n");
    emit(line.data);
}
} // namespace heap

#ifdef __PPU__
inline void sampleHeap(const char* run, const char* stage, std::uint32_t tick,
        std::uint32_t available, void (*emit)(const char*)) {
    heap::sample(run, stage, tick, available, emit, [] { return ::mallinfo(); });
}
#endif
} // namespace barony::metrics
#endif
