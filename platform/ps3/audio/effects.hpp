#pragma once

#include "clip.hpp"
#include "mixer.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>

namespace barony::audio {
struct EffectSlots {
    static constexpr unsigned shared = 8, foreground = 4, background = 7;
    static constexpr unsigned count = shared+foreground+background;

    template<class Claim>
    static bool assign(unsigned id, unsigned level, Bus bus, bool spatial, float left, float right, Claim claim) {
        auto request = [&](unsigned first, unsigned slots) {
            for (unsigned i=0; i<slots; ++i)
                if (claim(first+(id+i)%slots)) return true;
            return false;
        };
        // Dozens of entities request 35-second ambience or torch loops on
        // the first tick. Keep the two longest sounds in separate pairs and
        // give running water and lava one voice each.
        constexpr unsigned base = shared+foreground;
        if (bus == Ambient) {
            if (id == 149) return request(base, 2);
            // Fire-wave magic uses the same effect as torches at higher volume.
            if (level >= 128 && request(base+6, 1)) return true;
            return request(base+2, 2);
        }
        if (bus == Environment) return request(base+(id==135 ? 4 : 5), 1);

        // Panning preserves the sum of squared gains. Keep four extra voices
        // for nearby interactions (up to five tiles), local UI and alerts.
        const bool close = !spatial || left*left+right*right >= .5f;
        return request(0,shared) || (close && request(shared,foreground));
    }
};

// Immutable after publication. Copy into the usual voice ring
// so the output callback never needs a cache pin or a second playback path.
struct WarmEffect {
    Clip clip;
    const float* pcm = nullptr;
    unsigned frames = 0;
    unsigned read(float* dst, unsigned offset, unsigned count) const {
        if (offset >= frames) return 0;
        const unsigned n = std::min(count, frames-offset);
        std::memcpy(dst, pcm+2*offset, n*2*sizeof(float));
        return n;
    }
};

class EffectBank {
    // sound/sounds.txt IDs. Doors, gates, casting, projectile sounds, menus,
    // damage, weapon swings and levers. Other effects still stream on demand.
    static constexpr unsigned ids[] = {21, 22, 81, 82, 169, 170, 164, 171, 172,
        163, 137, 138, 139, 28, 23, 24, 25, 26, 27, 56, 57, 58};
    static constexpr unsigned slots = sizeof(ids)/sizeof(ids[0]);
    static constexpr unsigned capacity = 8*1024*1024/(2*sizeof(float));
    std::unique_ptr<float[]> samples;
    WarmEffect entries[slots]{};
    Decoder decoder;
    unsigned next = 0, used = 0, pending = 0;
    Clip building;
public:
    std::atomic<unsigned> ready{0};

    const WarmEffect* find(const Clip& clip) const {
        const unsigned available = ready.load(std::memory_order_acquire);
        for (unsigned i=0; i<available; ++i)
            if (entries[i].clip == clip) return &entries[i];
        return nullptr;
    }

    bool done() const { return next == slots || used == capacity; }

    // Preload thread only. Spend at most one chunk per pass. Never
    // publish a partial clip. A miss, a changed theme or allocation failure
    // uses the regular decoder without waiting for this work to finish.
    template<std::size_t N>
    void prepare(const char* directory, const char (*paths)[N], unsigned count, const char* theme) {
        if (done()) return;
        if (!samples) {
            samples.reset(new (std::nothrow) float[capacity*2]);
            if (!samples) { next = slots; return; }
        }
        if (!pending) {
            const unsigned id = ids[next];
            if (id >= count) { ++next; return; }
            building = {paths[id], theme};
            if (!building.open(directory, decoder)) { ++next; return; }
        }
        const unsigned limit = std::min(2048u, capacity-used-pending);
        const unsigned n = decoder.read(samples.get()+2*(used+pending), limit, false);
        pending += n;
        if (n == limit && used+pending < capacity) return;
        if (n < limit && pending) {
            const unsigned index = ready.load(std::memory_order_relaxed);
            entries[index] = {building, samples.get()+2*used, pending};
            ready.store(index+1, std::memory_order_release);
            used += pending;
        }
        decoder.close();
        pending = 0;
        ++next;
    }

    void clear() {
        decoder.close();
        samples.reset();
        next = used = pending = 0;
        ready.store(0);
    }
};
}
