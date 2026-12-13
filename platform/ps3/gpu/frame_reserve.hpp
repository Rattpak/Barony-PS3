#pragma once

#include "../debug_marker.hpp"

namespace barony::gpu::detail {
constexpr unsigned normalFrameWords = 512;

#ifndef NDEBUG
// A launch-time experiment only. A short read, trailing data or an invalid
// request leaves the normal reservation intact. Keep one word for the jump.
inline unsigned frameWords(std::FILE* marker, unsigned capacity)
{
    constexpr unsigned trial = 4096;
    return capacity > trial && debug::requested(marker) ? trial : normalFrameWords;
}
#endif
} // namespace barony::gpu::detail
