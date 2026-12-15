#pragma once

// The Debug walk scenario requests these checks only after its final timed
// view. No Release control, allocation or frame readback.
namespace barony::scene_check {
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG)
inline bool reference = false;
inline int request = -1;
inline unsigned voxelResults = 0;
inline unsigned worldResults = 0;
inline unsigned sceneryResults = 0;
inline bool failed = false;
#else
inline constexpr bool reference = false;
#endif
}
