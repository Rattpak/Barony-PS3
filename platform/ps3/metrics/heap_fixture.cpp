#define BARONY_HEAP_TEST
#include "heap.hpp"

#if defined(__PPU__) && !defined(NDEBUG)
#include <sys/tty.h>
static void output(const char* text) {
    u32 sent = 0;
    sysTtyWrite(0, text, std::strlen(text), &sent);
}
int main() {
    barony::metrics::sampleHeap("0123456789abcdef", "progress", 10, 123, output);
}
#elif !defined(NDEBUG)
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <thread>
namespace {
using barony::metrics::heap::sample;
constexpr auto run = "0123456789abcdef";
struct Info { unsigned arena, uordblks, fordblks, ordblks, keepcost; };
int emitted = 0, reads = 0;
Info readInfo() { ++reads; return {1000, 600, 400, 15, 200}; }
void fail(const char*) { assert(false); }
void sink(const char* line) {
    ++emitted;
    assert(!std::strcmp(line, "BNY_HEAP 1 0123456789abcdef progress 10 123 1000 600 400 15 200\n"));
    sample(run, "progress", 0, 1, fail, readInfo);
    std::thread([] { sample(run, "memory", 0, 1, fail, readInfo); }).join();
    std::fputs(line, stdout);
}
}
int main() {
    for (auto id : {"", "123", "0123456789abcdef0", "0123456789abcdeG"})
        sample(id, "progress", 10, 123, fail, readInfo);
    for (auto stage : {"allocationFailure", "invalid", "progress\n", ""})
        sample(run, stage, 10, 123, fail, readInfo);
    sample(run, "memory", 10, 123, nullptr, readInfo);
    assert(!reads && !emitted);
    sample(run, "progress", 10, 123, sink, readInfo);
    sample(run, "progress", 10, 123, sink, readInfo);
    assert(reads == 2 && emitted == 2);
    sample(run, "menuMemory", UINT32_MAX, UINT32_MAX, [](const char* line) {
        assert(!std::strcmp(line,
            "BNY_HEAP 1 0123456789abcdef menuMemory 4294967295 4294967295 "
            "4294967295 4294967295 4294967295 4294967295 4294967295\n"));
    }, [] { return Info{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}; });
}
#else
int main() {}
#endif
