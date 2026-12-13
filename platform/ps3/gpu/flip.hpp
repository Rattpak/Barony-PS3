#pragma once
#include <stdint.h>

namespace barony::gpu::detail {
// The command buffer contains one WaitFlip followed by a backend label.
// Only the CPU wait can move. No second flip may be submitted in the gap.
struct FlipState {
    bool pending = false, stream = false;
#ifndef NDEBUG
    bool enabled = true;
    unsigned atPresent = 0, atUpdate = 0, atFence = 0, atAllocation = 0;
    unsigned submitted = 0, completed = 0, single = 0, doubled = 0, longer = 0, invalid = 0;
    uint64_t queuedAt = 0, ageUs = 0, waitUs = 0, blanks = 0;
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
