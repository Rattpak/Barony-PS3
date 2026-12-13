#pragma once

#ifdef BARONY_PS3_DEBUG_PROFILE
namespace barony::render::corners {
constexpr unsigned bits = 6;
constexpr unsigned slots = 1u << bits;
inline bool enabled = false;
#ifndef __PPU__
// The recording fixture checks that its comparison actually reused corners.
inline unsigned hits = 0;
#endif
} // namespace barony::render::corners
#endif
