#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>

#if defined(BARONY_PS3) && defined(BARONY_PS3_CONTENT_INDEX)
#include <sys/file.h>
#include <sys/thread.h>
#endif

namespace barony::ui {
// The first hit, callout and skill selection otherwise open dozens of files
// during play. Keep compressed bytes across levels, keyed by mounted path.
inline constexpr const char* hudPanels[] = {
    "images/ui/HUD/lvluptext.png",
    "images/ui/HUD/HUD_StatUp_STR_00.png",
    "images/ui/HUD/HUD_StatUp_DEX_00.png",
    "images/ui/HUD/HUD_StatUp_CON_00.png",
    "images/ui/HUD/HUD_StatUp_INT_00.png",
    "images/ui/HUD/HUD_StatUp_PER_00.png",
    "images/ui/HUD/HUD_StatUp_CHA_00.png",
    "images/ui/HUD/statusfx/push.png",
    "images/ui/HUD/statusfx/stability.png",
    "images/ui/HUD/statusfx/paralyze.png",
    "images/ui/HUD/statusfx/poisoned.png",
    "images/ui/HUD/statusfx/bleed.png",
    "images/ui/HUD/statusfx/burning.png",
    "images/ui/HUD/statusfx/blind.png",
    "images/ui/HUD/statusfx/rooted.png",
    "images/ui/SkillSheet/Icons2/UI_Skills_Left_Full_00000000.png",
    "images/ui/SkillSheet/Icons2/UI_Skills_Right_Full_00000000.png",
    "images/ui/SkillSheet/UI_Skills_Icons_BG60_00.png",
    "images/ui/SkillSheet/UI_Skills_Icons_BG00Select_00.png",
    "images/ui/SkillSheet/UI_Skills_Icons_BG20Select_00.png",
    "images/ui/SkillSheet/UI_Skills_Icons_BG60Select_00.png",
    "images/ui/SkillSheet/UI_Skills_Icons_BG100Select_00.png",
    "images/ui/Glyphs/Stick_PS_R_Down_00.png",
    "images/ui/CharSheet/HUD_CharSheet_DEX_00.png",
    "images/ui/CharSheet/HUD_CharSheet_INT_00.png",
    "images/ui/CharSheet/HUD_CharSheet_CON_00.png",
    "images/ui/CharSheet/HUD_CharSheet_STR_00.png",
    "images/ui/CharSheet/HUD_CharSheet_PER_00.png",
    "images/ui/CharSheet/HUD_CharSheet_CHA_00.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_End_Damaged.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_End_F00.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_Base_01.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_Mid_01.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_End_F01.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_Base_02.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_Mid_02.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_End_F02.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_Base_03.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_Mid_03.png",
    "images/ui/HUD/allies/HUD_HPBar_Fill_End_F03.png",
    "images/ui/TextBubbles/Textbox_NPC_TL.png",
    "images/ui/TextBubbles/Textbox_NPC_T.png",
    "images/ui/TextBubbles/Textbox_NPC_TR.png",
    "images/ui/TextBubbles/Textbox_NPC_L.png",
    "images/ui/TextBubbles/Textbox_NPC_Color.png",
    "images/ui/TextBubbles/Textbox_NPC_R.png",
    "images/ui/TextBubbles/Textbox_NPC_BL.png",
    "images/ui/TextBubbles/Textbox_NPC_B.png",
    "images/ui/TextBubbles/Textbox_NPC_BR.png",
    "images/ui/TextBubbles/Textbox_NPC_Pointer.png",
    "images/achievements/BARONY_ACH_NATURAL_BORN_LEADER.png",
};

struct PngView {
    const void* data = nullptr;
    unsigned size = 0;
};

// Single producer of immutable, indexed PNG bytes. Only the render thread
// changes floors, submits paths, looks up results, or cancels a batch.
template<class IO, unsigned Files = 24, unsigned Bytes = 312 * 1024> class ItemPrefetch {
public:
    static constexpr unsigned maxKeys = Files;
    static constexpr unsigned stackSize = 64 * 1024;
    static constexpr unsigned capacity = Bytes;
    struct Floor {
        std::uint32_t seed;
        int level;
        bool secret;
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
    PngView find(const char* path) const {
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
inline ItemPrefetch<ItemReader, 96, 512 * 1024> hudIcons;
static_assert(sizeof(itemIcons) + itemIcons.stackSize <= 384 * 1024);
static_assert(sizeof(hudIcons) + hudIcons.stackSize <= 608 * 1024);
#endif
} // namespace barony::ui
