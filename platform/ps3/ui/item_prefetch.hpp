#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>

#if defined(BARONY_PS3) && defined(BARONY_PS3_CONTENT_INDEX)
#include <sys/file.h>
#include <sys/thread.h>
#endif

namespace barony::ui {
// Single producer of immutable, indexed PNG bytes. Only the render thread
// changes floors, submits paths, looks up results, or cancels a batch.
template<class IO> class ItemPrefetch {
public:
    static constexpr unsigned maxKeys = 24;
    static constexpr unsigned stackSize = 64 * 1024;
    static constexpr unsigned capacity = 312 * 1024;
    struct Floor {
        std::uint32_t seed;
        int level;
        bool secret;
    };
    struct View {
        const void* data = nullptr;
        unsigned size = 0;
    };
private:
    struct Entry {
        char path[256];
        unsigned offset, size;
        bool valid;
    };
    Entry entries[maxKeys];
    unsigned char bytes[capacity];
    unsigned count = 0, used = 0;
    Floor floor{};
    bool live = false, launched = false;
    IO io{};
    std::atomic<unsigned> published{0}, cancelled{0}, finished{0};

    static void worker(void* arg) {
        auto& batch = *static_cast<ItemPrefetch*>(arg);
        for (unsigned i = 0; i < batch.count; ++i) {
            if (batch.cancelled.load(std::memory_order_acquire)) break;
            auto& e = batch.entries[i];
            e.valid = IO::read(e.path, batch.bytes + e.offset, e.size);
            batch.published.store(i + 1, std::memory_order_release);
        }
        batch.finished.store(1, std::memory_order_release);
        IO::exitWorker();
    }

public:
    void cancel() {
        live = false;
        cancelled.store(1, std::memory_order_release);
    }

    bool begin(Floor next) {
        // Join only after all I/O has completed. On a rapid transition retry
        // next frame, never reuse storage still owned by the previous reader.
        if (launched && finished.load(std::memory_order_acquire) && io.join()) launched = false;
        if (live && next.seed == floor.seed && next.level == floor.level && next.secret == floor.secret)
            return false;
        if (launched) {
            cancel();
            return false;
        }
        published.store(0, std::memory_order_relaxed);
        count = used = 0;
        floor = next;
        live = true;
        return true;
    }

    bool full() const { return count == maxKeys || used == capacity; }
    bool add(const char* path, unsigned size) {
        if (!live || launched || full() || !size || size > capacity - used ||
            !path || !*path || std::strlen(path) >= sizeof(Entry::path)) return false;
        for (unsigned i = 0; i < count; ++i)
            if (!std::strcmp(entries[i].path, path)) return false;
        auto& e = entries[count++];
        std::strcpy(e.path, path);
        e.offset = used;
        e.size = size;
        used += size;
        return true;
    }

    void start() {
        if (!live || launched || !count) return;
        cancelled.store(0, std::memory_order_relaxed);
        finished.store(0, std::memory_order_relaxed);
        launched = io.launch(worker, this, stackSize);
    }

    // Borrowed only for the immediate, synchronous SDL decode. A miss,
    // partial read, or changed physical theme path takes the ordinary path.
    View find(const char* path) const {
        if (!live) return {};
        const unsigned n = published.load(std::memory_order_acquire);
        for (unsigned i = 0; i < n; ++i) {
            const auto& e = entries[i];
            if (e.valid && !std::strcmp(e.path, path)) return {bytes + e.offset, e.size};
        }
        return {};
    }

    void shutdown() {
        cancel();
        if (launched && io.join()) launched = false;
    }
};

#if defined(BARONY_PS3) && defined(BARONY_PS3_CONTENT_INDEX)
struct ItemReader {
    sys_ppu_thread_t id{};
    bool launch(void (*fn)(void*), void* arg, unsigned stack) {
        char name[] = "Barony Icons";
        return sysThreadCreate(&id, fn, arg, 1500, stack, THREAD_JOINABLE, name) == 0;
    }
    bool join() {
        u64 result;
        return sysThreadJoin(id, &result) == 0;
    }
    static void exitWorker() { sysThreadExit(0); }
    static bool read(const char* path, void* bytes, unsigned size) {
        s32 fd;
        if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, nullptr, 0)) return false;
        sysFSStat stat;
        u64 n = 0;
        const bool ok = !sysLv2FsFStat(fd, &stat) && stat.st_size == size &&
            !sysLv2FsRead(fd, bytes, size, &n) && n == size;
        return !sysLv2FsClose(fd) && ok;
    }
};
inline ItemPrefetch<ItemReader> itemIcons;
static_assert(sizeof(itemIcons) + itemIcons.stackSize <= 384 * 1024);
#endif
} // namespace barony::ui
