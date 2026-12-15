#pragma once
#include <stdint.h>

namespace barony::gpu::detail {
// Keep at most one unconfirmed display change. A third scanout surface
// lets RSX start drawing while the preceding frame waits for vblank.
// Vertex stream storage has two independent lanes in either mode.
struct Rotation {
    unsigned back=1, submitted=0, lane=1;
    bool triple=false;
    void advance() {
        submitted=back;
        back=triple ? (back==2 ? 0 : back+1) : (back^1);
        lane^=1;
    }
};
struct FlipState {
    bool pending = false, stream = false;
#ifndef NDEBUG
    bool enabled = true;
    unsigned atPresent = 0, atUpdate = 0, atFence = 0, atAllocation = 0;
    unsigned submitted = 0, completed = 0, single = 0, doubled = 0, longer = 0, invalid = 0;
    uint64_t queuedAt = 0, ageUs = 0, waitUs = 0, blanks = 0;
    uint64_t backendUs = 0, scanoutUs = 0;
    uint64_t queuePhaseUs = 0, missedPhaseUs = 0;
    unsigned behind = 0, unknownPhase = 0;
    int64_t lastUs = 0;
    void submit(uint64_t t) {
        pending = true;
        queuedAt = t;
        ++submitted;
    }
    void complete(uint64_t start, uint64_t end, int64_t flipTime, uint64_t vblanks) {
        if (completed) {
            if (lastUs <= 0 || flipTime <= lastUs) ++invalid;
            else {
                const int64_t dt = flipTime - lastUs;
                // Phase at the instant we ask for this flip, relative to
                // the preceding completed display change. A submission
                // after the next vblank is already late on the PPU side.
                const int64_t phase=int64_t(queuedAt)-lastUs;
                if (phase<0 || phase>1000000) ++unknownPhase;
                else {
                    queuePhaseUs+=phase;
                    if (dt>=25000) {
                        missedPhaseUs+=phase;
                        if (phase>=16684) ++behind;
                    }
                }
                // Classify 60 Hz display intervals by the nearest refresh.
                // The raw flip time and vblank counter are logged too.
                if (dt < 8333) ++invalid;
                else if (dt < 25000) ++single;
                else if (dt < 41667) ++doubled;
                else ++longer;
            }
        }
        lastUs = flipTime;
        blanks = vblanks;
        ageUs += end - queuedAt; // upper bound including concurrent PPU work
        waitUs += end - start;
        ++completed;
        pending = false;
    }
#else
    static constexpr bool enabled = true;
#endif
    // Freeze the choice before the first draw, after verifying the command
    // arena and both stream allocations. The fallback keeps one full range.
    void configure(bool requested, bool arenaReady) {
        stream = requested && arenaReady && enabled;
    }
    // Serial zero denotes a new allocation with no RSX consumers. Reserve
    // it even when the 32-bit backend label wraps.
    static constexpr uint32_t next(uint32_t serial) {
        return serial == UINT32_MAX ? 1u : serial + 1;
    }
    unsigned capacity(unsigned total) const { return stream ? total/2 : total; }
    unsigned first(unsigned total, unsigned back) const { return stream ? (total/2)*back : 0; }
    // While recording the second stream, serial identifies the queued flip.
    // Resources in the frame being built are marked with next(serial).
    bool previous(uint32_t lastUse, uint32_t serial) const {
        return stream && pending && lastUse && lastUse == serial;
    }
};
inline FlipState flipState;
} // namespace barony::gpu::detail
