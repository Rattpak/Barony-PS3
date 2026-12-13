#pragma once

#include <algorithm>
#include <cmath>

namespace barony::audio {
// One block of lookahead lets us ramp down before a peak, even when
// several voices attack on the first sample of the next block. Both
// channels use the same envelope so the stereo image stays in place.
template<unsigned Frames>
class StereoLimiter {
    alignas(128) float pending[Frames*2]{};
    float gain=1.f, pendingLimit=1.f;
public:
    void process(float (&samples)[Frames*2]) {
        constexpr float ceiling=.98f;
        constexpr float release=Frames/(48000.f*.12f);
        float peak=0.f;
        for (float x:samples) peak=std::max(peak,std::fabs(x));
        const float limit=peak>ceiling ? ceiling/peak : 1.f;
        // Keep both ends of the ramp below the previous block's limit,
        // and reach the incoming block's limit before it can be heard.
        const float target=std::min({gain+release,pendingLimit,limit});
        const float step=(target-gain)/Frames;
        for (unsigned i=0;i<Frames;++i) {
            const float scale=gain+step*i;
            for (unsigned channel=0;channel<2;++channel) {
                const auto j=2*i+channel;
                const auto next=samples[j];
                samples[j]=pending[j]*scale;
                pending[j]=next;
            }
        }
        pendingLimit=limit;
        gain=target;
    }
};
} // namespace barony::audio
