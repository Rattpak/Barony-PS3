#pragma once
#include "profile.hpp"

namespace barony::storage {
#ifdef BARONY_PS3_POOL_STATS
unsigned workspaceBytes() noexcept;
#endif
// Optional, read-only warmup. Normal readers still decide what to load.
Result primeProgressReads() noexcept;

// Stage only the Continue button's initial enabled state. The normal slot
// listing, load and character validation always go through the game again.
bool primeContinue(const char* tutorialPath, bool (*anySave)()) noexcept;
bool takeContinue(bool& available) noexcept;

// Only the title confirmation handler may defer these two incidental
// writes. Its scope ends before the menu accepts additional input.
class TitleWrites {
    bool collecting = false;
public:
    TitleWrites() noexcept;
    ~TitleWrites();
    TitleWrites(const TitleWrites&) = delete;
    TitleWrites& operator=(const TitleWrites&) = delete;
};

// Drain before relinquishing sysutil callbacks. Returns the first failure.
Result drainTitleWrites() noexcept;
bool pollTitleWrites(Result& result) noexcept;
} // namespace barony::storage
