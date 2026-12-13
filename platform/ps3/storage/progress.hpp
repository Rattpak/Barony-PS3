#pragma once

#include "profile.hpp"

namespace barony::storage {
// Keep the three ancillary JSON documents distinct on disk. Only their
// system service calls are shared. Character saves always commit separately.
struct Progress {
    Bytes items, unlocks, achievements;
    bool multiplayerItems = false;
};
Result publishProgress(const Progress& progress, std::time_t stamp) noexcept;
// Implemented alongside the game serializers in mod_tools.cpp.
void saveProgress(bool notify);
}
