#pragma once

#include <string>
#include <unordered_map>

namespace barony::pad {
using Layout = std::unordered_map<std::string, std::string>;

// A per-player remap is a bare button/axis name. System defaults already
// include the PadN prefix, with hidden actions inheriting the system mapping.
inline const char* promptButton(const char* action, const Layout& remap, const Layout& system,
                                const char* hidden) {
    const auto custom = remap.find(action);
    if (custom != remap.end() && custom->second != hidden) {
        const auto& key = custom->second;
        // Unbound entries and shared keyboard-only shortcuts have no pad glyph.
        if (key.rfind("Button", 0) == 0 || key.rfind("Stick", 0) == 0 || key.rfind("Dpad", 0) == 0 ||
            key == "LeftTrigger" || key == "RightTrigger") return key.c_str();
        return nullptr;
    }
    const auto fallback = system.find(action);
    if (fallback == system.end()) return nullptr;
    const auto& key = fallback->second;
    return key.size() > 4 && key.compare(0, 3, "Pad") == 0 ? key.c_str() + 4 : nullptr;
}
} // namespace barony::pad
