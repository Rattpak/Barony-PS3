#pragma once

#if !defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_PS3_DEBUG_PROFILE) || defined(NDEBUG)
#error The test profile requires its own Debug savedata transport.
#endif

#ifndef BARONY_SAVEDATA_TEST
#include <cstdio>
#include <sys/tty.h>
// Write each checkpoint immediately, including those inside the worker.
// A blocked system call may never return control to a stdio flush.
#define BNY_SAVE_TRACE(...) do { \
    char line[128]; \
    const int n = std::snprintf(line, sizeof(line), "BNY_SAVE " __VA_ARGS__); \
    u32 count = 0; \
    if (n > 0 && n < static_cast<int>(sizeof(line))) sysTtyWrite(0, line, n, &count); \
} while (false)
#else
#define BNY_SAVE_TRACE(...) ((void)0)
#endif

namespace barony::storage::detail {
inline constexpr char fixtureDirectory[] = "BNYD30001-TEST";
inline constexpr char fixtureOwner[] = "BNYTST1";
inline constexpr char fixtureTitle[] = "Barony storage check";
inline constexpr char fixtureMarker[] = R"({"project":"Barony PS3","fixture":"savedata-v1","settings":17})";
enum class Fault { none, full, torn };
void inject(Fault fault);
}
