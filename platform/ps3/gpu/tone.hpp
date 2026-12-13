#pragma once
#include <cmath>
#include <cstdint>

namespace barony::gpu::detail {
// Desktop draw.cpp applies pow(1 - exp(-radiance * exposure), 1 / gamma)
// per component. Use its dark-scene exposure limit and default gamma with
// a small static lookup, never a CPU readback of the scene framebuffer.
constexpr unsigned toneEntries=1024;
inline std::uint32_t toneEntry(unsigned i) {
    const float x=(float(i)+.5f)/toneEntries;
    const float y=std::pow(1.f-std::exp(-x*4.f),1.f/.75f);
    const unsigned channel=unsigned(y*255.f+.5f);
    return 0xff000000u | (channel*0x010101u);
}
}
