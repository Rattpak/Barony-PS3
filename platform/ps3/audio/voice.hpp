#pragma once
#include "mixer.hpp"
#include <atomic>
#include <cstdint>

namespace barony::audio {
enum Phase : unsigned { Idle, Claimed, Requested, Playing, Finishing };
struct Gains {
    std::atomic<unsigned> levels[Buses]{};
    std::atomic<unsigned> paused{0};
    void set(Bus bus, float value) {
        levels[bus].store(unsigned((value < 0.f ? 0.f : value > 1.f ? 1.f : value)*65536.f));
    }
};

// Only the decoder publishes written frames. Only the output thread advances
// read. A slot is returned to the caller after the last buffer has drained.
struct Voice {
    static constexpr unsigned capacity=16384;
    std::atomic<unsigned> phase{Idle}, read{0}, written{0};
    Bus bus{};
    bool spatial{};
    unsigned id{};
    float left{}, right{};
#ifdef BARONY_PS3_DEBUG_PROFILE
    unsigned shortBlocks=0; // output thread only, inspected after join
#endif
    alignas(128) float pcm[capacity*2];
    bool claim() {
        unsigned free=Idle;
        return phase.compare_exchange_strong(free,Claimed);
    }
    void request(unsigned sound, Bus group, float l, float r, bool world) {
        id=sound; bus=group; left=l; right=r; spatial=world;
        phase.store(Requested);
    }
    void mix(float* dst, unsigned frames, const Gains& gains, bool paused) {
        auto state=phase.load();
        if (state!=Playing && state!=Finishing) return;
        if (paused && (spatial || bus==Music)) return;
        const float scale=gains.levels[bus].load()*(1.f/65536.f);
        const float l=left*scale, r=right*scale;
        auto at=read.load();
        const auto end=written.load();
        auto count=end-at;
        if (count>frames) count=frames;
#ifdef BARONY_PS3_DEBUG_PROFILE
        if (count<frames && state==Playing) ++shortBlocks;
#endif
        for(unsigned i=0;i<count;++i) {
            unsigned j=((at+i)&(capacity-1))*2;
            dst[2*i] += pcm[j]*l;
            dst[2*i+1] += pcm[j+1]*r;
        }
        read.store(at+count);
        if(state==Finishing && at+count==end) phase.store(Idle);
    }
};
}
