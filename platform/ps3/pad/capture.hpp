#pragma once

#include <string>

namespace barony::pad {

// SDL events identify the device instance, which increments on every
// reconnect. The game's saved bindings and glyphs use a one-digit player
// number, even when the source event was e.g. Pad12ButtonX.
inline std::string bindingForPlayer(const std::string& raw, int player) {
    if (raw.compare(0, 3, "Pad") != 0 || player < 0 || player > 9) return raw;
    const auto end = raw.find_first_not_of("0123456789", 3);
    if (end == 3 || end == std::string::npos) return raw;
    return "Pad" + std::to_string(player) + raw.substr(end);
}

} // namespace barony::pad
