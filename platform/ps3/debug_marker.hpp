#pragma once

#ifndef NDEBUG
#include <cstdio>

namespace barony::debug {
// Launch markers accept one ASCII '1' and an optional LF or CRLF.
inline bool requested(std::FILE* marker)
{
    if (!marker) return false;
    char data[4]{};
    const auto n = std::fread(data, 1, sizeof(data), marker);
    return !std::ferror(marker) && std::feof(marker) && data[0] == '1' &&
        (n == 1 || (n == 2 && data[1] == '\n') ||
         (n == 3 && data[1] == '\r' && data[2] == '\n'));
}
} // namespace barony::debug
#endif
