#pragma once

#include "decoder.hpp"
#include "../content/index.h"
#include <cstdio>

namespace barony::audio {
// Names come from the immutable sound table or music literals. Theme prefixes
// are the game's static holidayThemeDirs entries, sampled on the main thread.
struct Clip {
    const char* name = nullptr;
    const char* theme = nullptr;

    bool operator==(const Clip& other) const {
        return name == other.name && theme == other.theme;
    }

    // Decoder thread only. Return the actual prefix for diagnostics. A missing
    // or unreadable override must not silence the original track.
    const char* open(const char* directory, Decoder& decoder) const {
        auto tryOpen = [&](const char* prefix) {
            char path[768];
            const int n = std::snprintf(path, sizeof path, "%s%s%s", directory, prefix, name);
            if (n < 1 || n >= int(sizeof path)) return false;
            const auto kind = barony_lookup(path, path, sizeof path, nullptr);
            return (kind == BARONY_FILE || kind == BARONY_OUTSIDE) && decoder.open(path);
        };
        if (theme && *theme && tryOpen(theme)) return theme;
        return tryOpen("") ? "" : nullptr;
    }
};
}
