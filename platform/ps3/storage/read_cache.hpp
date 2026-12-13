#pragma once

#include "device.hpp"

#include <chrono>
#include <cstring>

namespace barony::storage::detail {

// The native title is the only writer while its user is active. Keep brief
// snapshots to satisfy successive menu queries, including the save timestamp
// used by the game hash. Neither a commit nor its readback uses this cache.
class ReadCache {
public:
#if (defined(BARONY_PS3_DEBUG_PROFILE) && !defined(BARONY_NATIVE_GAME)) || defined(BARONY_PS3_STORAGE_PROBE)
    // Development files can change on the host and the diagnostic probe
    // must exercise every native read and detect deliberate damage.
    static constexpr bool enabled = false;
#else
    static constexpr bool enabled = true;
#endif
    static constexpr std::size_t capacity = enabled ? 128 * 1024 : 0;
    static constexpr std::uint64_t lifetimeMs = 15000;
#ifdef BARONY_SAVEDATA_TEST
    inline static std::uint64_t simulatedMs = 0;
#endif

    void clear() noexcept { count = used = 0; }

    bool get(Key key, Bytes& out, std::time_t& stamp) {
        if constexpr (!capacity) return false;
        expire(now());
        for (std::size_t i = 0; i < count; ++i) {
            const auto& entry = entries[i];
            if (entry.key != key) continue;
            const auto* first = arena.data() + entry.offset;
            out.assign(first, first + entry.length);
            stamp = entry.stamp;
            return true;
        }
        return false;
    }

    // Called on a miss after the envelope, key, generation and CRC passed.
    // The fixed arena avoids heap fragmentation and bounds resident storage.
    void insert(Key key, const Bytes& bytes, std::time_t stamp) noexcept {
        if constexpr (!capacity) return;
        if (bytes.empty() || bytes.size() > capacity) return;
        const auto acquired = now();
        expire(acquired);
        while (count == entries.size() || bytes.size() > capacity - used) dropOldest();
        std::memcpy(arena.data() + used, bytes.data(), bytes.size());
        entries[count++] = {key, used, bytes.size(), stamp, acquired};
        used += bytes.size();
    }

private:
    struct Entry {
        Key key;
        std::size_t offset, length;
        std::time_t stamp;
        std::uint64_t acquired;
    };
    std::array<std::uint8_t, capacity> arena{};
    std::array<Entry, 8> entries{};
    std::size_t count = 0, used = 0;

    static std::uint64_t now() noexcept {
#ifdef BARONY_SAVEDATA_TEST
        return simulatedMs;
#else
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
#endif
    }
    void expire(std::uint64_t time) noexcept {
        // Never extend the lifetime on a hit. Clock rollback also expires.
        while (count && time - entries[0].acquired >= lifetimeMs) dropOldest();
    }
    void dropOldest() noexcept {
        const auto length = entries[0].length;
        used -= length;
        std::memmove(arena.data(), arena.data() + length, used);
        --count;
        for (std::size_t i = 0; i < count; ++i) {
            entries[i] = entries[i + 1];
            entries[i].offset -= length;
        }
    }
};
} // namespace barony::storage::detail
