#pragma once

#include "../gpu/surface_size.hpp"
#include <cstddef>
#include <cstdint>

// Main render thread only. A cache entry belongs to the persistent Image
// or Text wrapper. Evicting its pixels never frees or moves that wrapper.
namespace barony::ui {
struct Stats {
    std::size_t cpu = 0, rsx = 0, peakCpu = 0, peakRsx = 0;
    std::size_t names = 0, peakNames = 0;
    unsigned residents = 0, evictions = 0, reloads = 0, denied = 0;
};

struct Entry {
    Entry() = default;
    Entry(const Entry&) = delete;
    Entry& operator=(const Entry&) = delete;
    bool resident() const noexcept { return owner != nullptr; }
private:
    friend class Pool;
    Entry *older = nullptr, *newer = nullptr;
    void* owner = nullptr;
    void (*drop)(void*) = nullptr;
    std::size_t cpu = 0, rsx = 0;
    std::uint32_t lastUsed = 0;
    bool loaded = false;
};

class Pool {
    const std::size_t target, limit;
    Entry *first = nullptr, *last = nullptr;
    Stats usage{};
    std::uint32_t frame = 1;

    void unlink(Entry& entry) noexcept {
        if (entry.older) entry.older->newer = entry.newer;
        else first = entry.newer;
        if (entry.newer) entry.newer->older = entry.older;
        else last = entry.older;
        entry.older = entry.newer = nullptr;
    }
    void append(Entry& entry) noexcept {
        entry.older = last;
        if (last) last->newer = &entry;
        else first = &entry;
        last = &entry;
    }
    bool evict(bool preferLarge = false) {
        if (!first || first->lastUsed == frame) return false;
        auto* entry = first;
        // An old loading screen is cheaper to discard than a whole HUD.
        // All entries touched this frame occupy the tail and stay pinned.
        if (preferLarge) {
            for (auto* e = first; e && e->lastUsed != frame; e = e->newer) {
                if (e->rsx >= 1024 * 1024 || e->cpu >= 1024 * 1024) {
                    entry = e;
                    break;
                }
            }
        }
        auto* owner = entry->owner;
        auto drop = entry->drop;
        detach(*entry);
        ++usage.evictions;
        drop(owner);
        return true;
    }
public:
    constexpr Pool(std::size_t warm, std::size_t hard) : target(warm), limit(hard) {}
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    const Stats& stats() const noexcept { return usage; }
    std::uint32_t epoch() const noexcept { return frame; }
    bool cold(const Entry& e) const noexcept { return !e.resident() && frame - e.lastUsed > 2; }
    void accountName(std::size_t bytes) noexcept {
        usage.names += bytes;
        if (usage.peakNames < usage.names) usage.peakNames = usage.names;
    }
    void forgetName(std::size_t bytes) noexcept { usage.names -= bytes; }
    void touch(Entry& entry) noexcept {
        entry.lastUsed = frame;
        if (!entry.resident() || last == &entry) return;
        unlink(entry);
        append(entry);
    }
    // Called on explicit owner destruction, rerender, or a failed upload.
    void detach(Entry& entry) noexcept {
        if (!entry.resident()) return;
        unlink(entry);
        usage.cpu -= entry.cpu;
        usage.rsx -= entry.rsx;
        --usage.residents;
        entry.owner = nullptr;
        entry.drop = nullptr;
    }
    // The texture backend copies pixel data on upload and defers freeing
    // queued RSX allocations. CPU surface borrows are pinned until present.
    bool admit(Entry& e, void* owner, void (*drop)(void*), int w, int h, int pitch) {
        if (!owner || !drop || e.resident() || pitch <= 0 ||
                !gpu::detail::validRows(w, h, static_cast<std::size_t>(pitch)) ||
                static_cast<std::size_t>(h) > limit / static_cast<std::size_t>(pitch)) {
            ++usage.denied;
            return false;
        }
        const std::size_t cpu = static_cast<std::size_t>(pitch) * h;
        const std::size_t rsx = gpu::detail::storage(w, h, false).bytes;
        if (rsx > limit) { ++usage.denied; return false; }
        while (usage.cpu > limit - cpu || usage.rsx > limit - rsx) {
            if (!evict()) { ++usage.denied; return false; }
        }
        if (e.loaded) ++usage.reloads;
        e.loaded = true;
        e.lastUsed = frame;
        e.owner = owner;
        e.drop = drop;
        usage.cpu += e.cpu = cpu;
        usage.rsx += e.rsx = rsx;
        ++usage.residents;
        if (usage.peakCpu < usage.cpu) usage.peakCpu = usage.cpu;
        if (usage.peakRsx < usage.rsx) usage.peakRsx = usage.rsx;
        append(e);
        return true;
    }
    void endFrame() {
        // Keep the working set for this frame. Shed older payloads above
        // the warm target, then make today's entries eligible next frame.
        while ((usage.cpu > target || usage.rsx > target) && evict(true)) {}
        if (++frame == 0) frame = 1;
    }
};

inline constexpr std::size_t MiB = 1024 * 1024;
inline Pool images{12 * MiB, 20 * MiB};
inline Pool text{4 * MiB, 8 * MiB};
inline void endFrame() { images.endFrame(); text.endFrame(); }
} // namespace barony::ui
