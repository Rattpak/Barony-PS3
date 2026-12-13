#pragma once

#include "clip.hpp"
#include "voice.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>

namespace barony::audio {
struct EffectSlots {
    static constexpr unsigned shared = 12, foreground = 8, background = 7;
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

        // Panning preserves the sum of squared gains. Keep extra voices
        // for nearby interactions (up to five tiles), local UI and alerts.
        const bool close = !spatial || left*left+right*right >= .5f;
        return request(0,shared) || (close && request(shared,foreground));
    }
};

// Immutable after publication, valid until both audio threads have stopped.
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

// Repeated hits can overlap more times than there are decoder rings. The
// output thread can read a completed clip directly without any file work,
// copying, allocation or locks. Each instance owns only its playback cursor.
struct BankVoice {
    std::atomic<unsigned> phase{Idle};
    const WarmEffect* clip = nullptr;
    unsigned at = 0;
    Bus bus{};
    bool spatial{};
    float left{}, right{};

    bool start(const WarmEffect* sound, Bus group, bool world, float l, float r) {
        unsigned idle = Idle;
        if (!phase.compare_exchange_strong(idle, Claimed, std::memory_order_acquire,
                                           std::memory_order_relaxed)) return false;
        clip = sound;
        bus = group;
        spatial = world;
        left = l;
        right = r;
        at = 0;
        phase.store(Playing, std::memory_order_release);
        return true;
    }
    void mix(float* dst, unsigned frames, const Gains& gains, bool paused) {
        if (phase.load(std::memory_order_acquire) != Playing || (paused && spatial)) return;
        const float scale = gains.levels[bus].load(std::memory_order_relaxed)*(1.f/65536.f);
        const float l = left*scale, r = right*scale;
        const unsigned n = std::min(frames, clip->frames-at);
        const auto* src = clip->pcm + 2*at;
        for (unsigned i=0; i<n; ++i) {
            dst[2*i] += src[2*i]*l;
            dst[2*i+1] += src[2*i+1]*r;
        }
        at += n;
        if (at == clip->frames) phase.store(Idle, std::memory_order_release);
    }
};

class EffectBank {
    // sound/sounds.txt IDs. Doors, gates, casting, projectile sounds, menus,
    // damage, weapon swings and levers. Other effects still stream on demand.
    static constexpr unsigned ids[] = {21, 22, 81, 82, 169, 170, 164, 171, 172,
        163, 137, 138, 139, 28, 23, 24, 25, 26, 27, 56, 57, 58,
        29, 30, 31, 183}; // Rat alert, rat death, miss and punch.
    static constexpr unsigned slots = sizeof(ids)/sizeof(ids[0]);
    static constexpr unsigned capacity = (8*1024+256)*1024/(2*sizeof(float));
    std::unique_ptr<float[]> samples;
    WarmEffect entries[slots]{};
    Decoder decoder;
    unsigned next = 0, used = 0, pending = 0;
    Clip building;
public:
    std::atomic<unsigned> ready{0};
#ifdef BARONY_PS3_POOL_STATS
    std::atomic<unsigned> reservedBytes{0};
#endif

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
#ifdef BARONY_PS3_POOL_STATS
            reservedBytes.store(capacity * 2 * sizeof(float), std::memory_order_relaxed);
#endif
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
#ifdef BARONY_PS3_POOL_STATS
        reservedBytes.store(0, std::memory_order_relaxed);
#endif
        next = used = pending = 0;
        ready.store(0);
    }
};
}
