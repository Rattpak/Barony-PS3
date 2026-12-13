#pragma once

#include <atomic>

class Entity;
class Stat;

namespace barony::memory {

// Count object payloads wherever they live, including copies in containers.
// Nested buffers, unused container capacity and allocator overhead are separate.
// This empty base needs no pointers, registry or allocation. The loader can
// construct objects while the main thread reads the diagnostic counters.
static_assert(std::atomic<unsigned>::is_always_lock_free);

template<class T>
class LivePayload {
    inline static std::atomic<unsigned> bytes{0};

protected:
    LivePayload() noexcept { bytes.fetch_add(sizeof(T), std::memory_order_relaxed); }
    LivePayload(const LivePayload&) noexcept : LivePayload() {}
    LivePayload& operator=(const LivePayload&) noexcept = default;
    ~LivePayload() { bytes.fetch_sub(sizeof(T), std::memory_order_relaxed); }

public:
    static unsigned resident() noexcept { return bytes.load(std::memory_order_relaxed); }
};

inline unsigned entityBytes() noexcept { return LivePayload<Entity>::resident(); }
inline unsigned statBytes() noexcept { return LivePayload<Stat>::resident(); }

} // namespace barony::memory
