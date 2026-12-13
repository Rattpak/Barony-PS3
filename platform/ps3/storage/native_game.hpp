#pragma once

// Only the two storage translation units need the generated Debug identity.
// Ordinary game code keeps the same logical output paths and FileIO routing.
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(BARONY_PS3) && __has_include(<ps3_identity.h>)
#include <ps3_identity.h>
#endif

#ifdef BARONY_NATIVE_GAME
#if !defined(BARONY_PS3_DEBUG_PROFILE) || defined(NDEBUG) || defined(BARONY_PS3_STORAGE_PROBE)
#error Native gameplay checks require a dedicated Debug game build
#endif
namespace barony::storage {
// Invoke before game initialization and after all profile users have exited.
// The source run ID is part of the build, never read from a staged profile.
bool nativeGame(bool finishing, const char* scenario, const char* runId, unsigned seed,
    void (*stage)(const char*, bool, const char*));
}
#endif
