#include "native_game.hpp"
#include "device.hpp"
#include "startup.hpp"
#ifdef BARONY_PS3_STORAGE_PROBE
#include "probe_internal.hpp"
#else
#define BNY_SAVE_TRACE(...) ((void)0)
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(BARONY_NATIVE_GAME)
#define BARONY_DEBUG_FILE_BANKS
#include <dirent.h>
#else
#ifdef BARONY_SAVEDATA_TEST
#include <thread>
// Compile the identical callbacks against the pinned public headers on Linux.
// Pointer mode SI is specific to the ILP32 PPU ABI.
#include <ppu-types.h>
#undef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#else
#include <sys/memory.h>
#include <sys/thread.h>
#include <sys/systime.h>
#include <sysutil/sysutil.h>
#endif
#include <sysmodule/sysmodule.h>
#include <sysutil/save.h>
#endif

namespace barony::storage {
namespace {
void (*pump)(bool) = nullptr;
#if !defined(BARONY_DEBUG_FILE_BANKS) && !defined(BARONY_SAVEDATA_TEST)
sys_ppu_thread_t mainThread = 0;
bool mainThreadKnown = false;

// All sysSave operations share the serialized journal gate. Reserve the
// service workspace once, before the game heap can consume the last 5 MiB
// of LV2 memory. The service borrows this handle until its blocking call
// returns. It never owns the container.
sys_mem_container_t saveContainer{};
constexpr unsigned saveWorkspaceSize = 5 * 1024 * 1024;
std::atomic<bool> reserved{false};
bool reserveSaveMemory() noexcept {
    if (reserved) return true;
    const auto rc = sysMemContainerCreate(&saveContainer, saveWorkspaceSize);
    BNY_SAVE_TRACE("container rc=%08x\n", unsigned(rc));
    if (rc) {
        std::printf("[storage] cannot reserve 5 MiB for savedata rc=%08x\n", unsigned(rc));
        return false;
    }
    reserved = true;
    return true;
}
bool releaseSaveMemory() noexcept {
    if (!reserved) return true;
    const auto rc = sysMemContainerDestroy(saveContainer);
    if (rc) {
        std::printf("[storage] cannot release savedata memory rc=%08x\n", unsigned(rc));
        return false;
    }
    reserved = false;
    return true;
}
#endif
}
#ifdef BARONY_PS3_POOL_STATS
unsigned workspaceBytes() noexcept {
#if defined(BARONY_DEBUG_FILE_BANKS) || defined(BARONY_SAVEDATA_TEST)
    return 0;
#else
    return reserved.load(std::memory_order_relaxed) ? saveWorkspaceSize : 0;
#endif
}
#endif
void setWaitPump(void (*present)(bool)) noexcept {
#if defined(BARONY_PS3) || defined(BARONY_SAVEDATA_TEST)
    // Never release a workspace while a worker still uses it.
    if (!present && drainTitleWrites() == Result::busy) return;
#endif
#if !defined(BARONY_DEBUG_FILE_BANKS) && !defined(BARONY_SAVEDATA_TEST)
    if (present) reserveSaveMemory();
    else releaseSaveMemory();
    // Failed registration must not enable the unregistered fallback,
    // which polls sysutil on the thread making the request.
    mainThreadKnown = present && sysThreadGetId(&mainThread) == 0;
#endif
    pump = present;
}

namespace detail {
#if !defined(BARONY_DEBUG_FILE_BANKS) && !defined(BARONY_PS3_STORAGE_PROBE)
#ifdef BARONY_SAVEDATA_TEST
static const auto ownerThread = std::this_thread::get_id();
static std::thread profileWorker;
bool foregroundThread() noexcept { return std::this_thread::get_id() == ownerThread; }
bool startProfileWorker(void (*work)()) noexcept {
    try { profileWorker = std::thread(work); }
    catch (...) { return false; }
    return true;
}
bool joinProfileWorker() noexcept {
    if (profileWorker.get_id() == std::this_thread::get_id()) return false;
    if (profileWorker.joinable()) profileWorker.join();
    return true;
}
#elif defined(BARONY_PS3)
static sys_ppu_thread_t profileWorker;
static bool launched = false;
static std::atomic<bool> profileDone{false};
static void (*profileTask)() = nullptr;
bool foregroundThread() noexcept {
    sys_ppu_thread_t id = 0;
    return pump && mainThreadKnown && sysThreadGetId(&id) == 0 && id == mainThread;
}
static void profileEntry(void*) {
    profileTask();
    profileDone.store(true, std::memory_order_release);
    sysThreadExit(0);
}
bool startProfileWorker(void (*work)()) noexcept {
    if (!foregroundThread() || launched) return false;
    profileTask = work;
    profileDone.store(false, std::memory_order_relaxed);
    char label[] = "BaronyProfile";
    launched = sysThreadCreate(&profileWorker, profileEntry, nullptr, 1002, 128 * 1024,
                               THREAD_JOINABLE, label) == 0;
    return launched;
}
bool joinProfileWorker() noexcept {
    if (!launched) return true;
    sys_ppu_thread_t caller = 0;
    if (!sysThreadGetId(&caller) && caller == profileWorker) return false;
    const bool foreground = foregroundThread();
    auto next = sysGetSystemTime() + 250000;
    bool enabled = foreground;
    while (!profileDone.load(std::memory_order_acquire)) {
        if (foreground) sysUtilCheckCallback();
        if (enabled && sysGetSystemTime() >= next) {
            try { pump(true); } catch (...) { enabled = false; }
            next = sysGetSystemTime() + 125000;
        }
        sysUsleep(1000);
    }
    u64 code = 0;
    if (sysThreadJoin(profileWorker, &code) || code) std::printf("[storage] profile worker join failed\n");
    launched = false;
    return true;
}
#endif
#endif

#ifdef BARONY_PS3_STORAGE_PROBE
static std::atomic<Fault> injected{Fault::none};
void inject(Fault fault) { injected.store(fault); }
#endif
namespace {
Key physicalKey(const char* n) {
    if (n[0] != 'P' || n[1] < '0' || n[1] > '9' ||
            n[2] < '0' || n[2] > '9' || n[3] < '0' || n[3] > '9' ||
            (n[4] != 'A' && n[4] != 'B') || std::memcmp(n + 5, ".BIN", 5))
        return badKey;
    const auto id = unsigned((n[1] - '0') * 100 + (n[2] - '0') * 10 + n[3] - '0');
    return id < keyCount ? id : badKey;
}

#ifdef BARONY_DEBUG_FILE_BANKS
// Only the development build can touch /app_home. The final component
// always comes from bankName, never from a caller-supplied filename.
Result ioError(bool reading) {
    if (reading && errno == ENOENT) return Result::missing;
    return errno == ENOSPC ? Result::noSpace : Result::io;
}

Result readFile(const char* path, Bytes& bytes) {
    using File = std::unique_ptr<FILE, int (*)(FILE*)>;
    File file(std::fopen(path, "rb"), std::fclose);
    if (!file) return ioError(true);
    if (std::fseek(file.get(), 0, SEEK_END)) return Result::io;
    const long length = std::ftell(file.get());
    if (length < 0 || std::fseek(file.get(), 0, SEEK_SET)) return Result::io;
    if (!length || static_cast<unsigned long>(length) > maxRecord) {
        bytes.assign(1, 0);
    } else {
        bytes.resize(static_cast<std::size_t>(length));
        if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size())
            return Result::io;
    }
    return std::fclose(file.release()) == 0 ? Result::ok : Result::io;
}

Result writeFile(const char* destination, const Bytes& value) {
    // Target Manager serves /app_home remotely. The original LV2 path
    // produced a complete staging file but failed before publishing it.
    // Write only the inactive generation with the proven stdio operations.
    // Journal::commit reopens both banks and checks every byte after close.
    auto* file = std::fopen(destination, "wb");
    if (!file) return ioError(false);
    Result result = Result::ok;
    if (std::fwrite(value.data(), 1, value.size(), file) != value.size() || std::fflush(file))
        result = ioError(false);
    if (std::fclose(file) && result == Result::ok) result = ioError(false);
    return result;
}

class ProfileDevice final : public Device {
    std::array<bool, keyCount> present{};
    bool indexed = false;
    bool mayContain(Key key) override {
        if (!indexed) {
            DIR* dir = opendir(profileRoot());
            if (!dir) return true;
            present.fill(false);
            for (;;) {
                errno = 0;
                const auto* entry = readdir(dir);
                if (!entry) break;
                if (std::strlen(entry->d_name) != 9) continue;
                const auto id = physicalKey(entry->d_name);
                if (id < keyCount) present[id] = true;
            }
            const bool complete = errno == 0;
            indexed = closedir(dir) == 0 && complete;
        }
        return !indexed || present[key];
    }
    Result fetch(Key key, Pair& pair) override {
        for (unsigned bank = 0; bank < 2; ++bank) {
            char path[64];
            std::snprintf(path, sizeof(path), "%s/%s", profileRoot(), bankName(key, bank).data());
            auto result = readFile(path, pair[bank]);
            if (result != Result::ok && result != Result::missing) return result;
        }
        return Result::ok;
    }
    Result store(Key key, unsigned bank, const Bytes& record, bool mirror) override {
        // A partial write may also create a physical file. Always inspect
        // this slot normally after a store, even if publication fails.
        present[key] = true;
        for (unsigned i = 0; i < (mirror ? 2u : 1u); ++i) {
            char path[64];
            std::snprintf(path, sizeof(path), "%s/%s", profileRoot(), bankName(key, bank ^ i).data());
            auto result = writeFile(path, record);
            if (result != Result::ok) return result;
        }
        return Result::ok;
    }
};
#else

#ifdef BARONY_PS3_STORAGE_PROBE
constexpr auto& directory = fixtureDirectory;
constexpr auto& owner = fixtureOwner;
#elif defined(BARONY_NATIVE_GAME)
// A disposable directory per pair. The system parameter block is written
// atomically with the first actual game file. Never adopt an existing name.
constexpr char origin[] = BARONY_NATIVE_GAME;
static_assert(sizeof(origin) == 17);
constexpr char owner[] = "BNYDBG1";
constexpr char gameTitle[] = "Barony gameplay check";
constexpr char subtitle[] = "Disposable game save";
char directory[sizeof("BNYD30001-G") + 16]{};
char marker[80]{};
enum class Access { closed, fresh, existing };
Access accessMode = Access::closed;
unsigned gameLoads = 0, gameWrites = 0;
bool validId(const char* id) {
    return id && std::strlen(id) == 16 && std::strspn(id, "0123456789abcdef") == 16;
}
#else
constexpr char directory[] = "BNYPS3001-PROFILE";
constexpr char owner[] = "BARONY1";
#endif
constexpr unsigned maxFiles = 2 * keyCount + 8;
static_assert(sizeof(directory) <= SYS_SAVE_MAX_DIRECTORY_NAME);
static_assert(sizeof(owner) <= SYS_SAVE_MAX_LIST_PARAMETER);
#ifndef BARONY_SAVEDATA_TEST
// The service uses 32-bit pointers and 64-bit timestamps in callback data.
static_assert(sizeof(sysSaveFileStatus) == 56 && offsetof(sysSaveFileStatus, filename) == 40);
static_assert(sizeof(sysSaveStatusIn) == 1704 && offsetof(sysSaveStatusIn, fileList) == 1636);
static_assert(sizeof(sysSaveFileOut) == 48 && sizeof(sysSaveCallbackResult) == 20);
#endif

struct Revision {
    std::uint64_t bytes;
    std::time_t modified;
};
using Revisions = std::array<std::array<Revision, 2>, keyCount>;

struct Transfer {
    Key key = badKey;
    std::array<Name, 2> names{};
    Pair* readback = nullptr;
    const Bytes* payload = nullptr;
    unsigned target = 0;
    bool mirror = false;
    unsigned char originalBanks = 0;
    std::uint64_t sizes[2]{};
    const Revision* prior = nullptr;
    Transfer() = default;
    explicit Transfer(Key k) : key(k), names{bankName(k, 0), bankName(k, 1)} {}
};

struct Request : Transfer {
    Transfer extra[2];
    unsigned count = 1;
    bool grouped = false;
    bool oversized = false;
    std::array<unsigned char, keyCount> present{};
    Revisions* revisions = nullptr;
    bool changed = false;
    unsigned next = 0;
    u32 expected = 0;
    Result result = Result::io;
    bool finished = false;
    bool noDirectory = false;
    std::atomic<bool> stopped{false};
    explicit Request(Key k) : Transfer(k) {}
    Transfer& record(unsigned i) { return i ? extra[i - 1] : static_cast<Transfer&>(*this); }

    void status(sysSaveCallbackResult& cb, sysSaveStatusIn& in, sysSaveStatusOut& out) {
        out = {};
        out.recreateMode = SYS_SAVE_RECREATE_MODE_OVERWRITE_NOT_CORRUPTED;
        cb.result = SYS_SAVE_CALLBACK_RESULT_ERROR;
        if (!in.isNew && (in.bindingInformation != SYS_SAVE_BIND_NO_ERROR ||
                std::strncmp(in.directoryStatus.directoryName, directory, sizeof(directory)) ||
                std::memcmp(in.getParam.listParameter, owner, sizeof(owner)))) {
            result = Result::wrongOwner;
            return;
        }
        if ((in.isNew && in.numFiles) || in.numFiles != in.totalFiles || in.numFiles > maxFiles ||
                (in.numFiles && !in.fileList)) {
            result = Result::incompatible;
            return;
        }
#ifdef BARONY_NATIVE_GAME
        if (accessMode == Access::closed || bool(in.isNew) != (accessMode == Access::fresh) ||
                (!in.isNew && (std::memcmp(in.getParam.title, gameTitle, sizeof(gameTitle)) ||
                std::memcmp(in.getParam.subtitle, subtitle, sizeof(subtitle)) ||
                std::memcmp(in.getParam.detail, marker, std::strlen(marker) + 1))) ||
                (payload && key > 0 && key < 200)) {
            result = Result::wrongOwner;
            return;
        }
#endif
        auto& seen = present;
        for (unsigned i = 0; i < in.numFiles; ++i) {
            const auto& file = in.fileList[i];
            if (file.fileType >= SYS_SAVE_FILETYPE_CONTENT_ICON0 &&
                    file.fileType <= SYS_SAVE_FILETYPE_CONTENT_SND0) continue;
            if (file.fileType != SYS_SAVE_FILETYPE_STANDARD_FILE) {
                result = Result::incompatible;
                return;
            }
            const char* n = file.filename;
            const auto id = physicalKey(n);
            const unsigned bank = n[4] == 'B';
            if (id >= keyCount || (seen[id] & (1u << bank))) {
                result = Result::incompatible;
                return;
            }
            seen[id] |= 1u << bank;
#ifdef BARONY_NATIVE_GAME
            if (id > 0 && id < 200) {
                result = Result::wrongOwner;
                return;
            }
#endif
            if (revisions) {
                auto& prior = (*revisions)[id][bank];
                if (prior.bytes != file.fileSize || prior.modified != file.mtime) changed = true;
                prior = {file.fileSize, file.mtime};
            }
#ifdef BARONY_PS3_STORAGE_PROBE
            if ((id != 99 && id != 199 && id != 200) ||
                    (id == 200 && file.fileSize != headerSize + sizeof(fixtureMarker) - 1)) {
                result = Result::wrongOwner;
                return;
            }
#endif
            for (unsigned r = 0; r < count; ++r) {
                auto& item = record(r);
                if (id != item.key) continue;
                if (item.prior && (item.prior[bank].bytes != file.fileSize ||
                        item.prior[bank].modified != file.mtime)) {
                    result = Result::wrongOwner;
                    return;
                }
                item.sizes[bank] = file.fileSize;
                if (item.readback) {
                    auto& data = (*item.readback)[bank];
                    if (grouped && file.fileSize > headerSize + progressLimit) oversized = true;
                    else if (file.fileSize < headerSize || file.fileSize > maxRecord) data.assign(1, 0);
                    else data.resize(static_cast<std::size_t>(file.fileSize));
                }
                break;
            }
        }
#ifdef BARONY_PS3_STORAGE_PROBE
        // Never adopt an existing directory, even an empty one. The one
        // immutable manifest record must already exist for every update.
        if ((!in.isNew && (seen[200] != 1 ||
                std::memcmp(in.getParam.title, fixtureTitle, sizeof(fixtureTitle)))) ||
                (payload && ((in.isNew && (key != 200 || target != 0 || mirror ||
                payload->size() != headerSize + sizeof(fixtureMarker) - 1 ||
                std::memcmp(payload->data() + headerSize, fixtureMarker, sizeof(fixtureMarker) - 1))) ||
                (!in.isNew && key != 99 && key != 199)))) {
            result = Result::wrongOwner;
            return;
        }
        if (payload && key == 99 && injected.load() == Fault::full) {
            result = Result::noSpace;
            cb.result = SYS_SAVE_CALLBACK_RESULT_NO_SPACE_LEFT;
            cb.missingSpaceKB = 1;
            return;
        }
#endif
        if (payload) {
            // A cached empty listing is enough for menu probes. A write
            // must recheck that the same banks are still present. Never
            // replace a character that appeared after the initial fetch.
            std::int64_t needed = in.isNew ? std::max<s32>(0, in.systemSizeKB) : 0;
            for (unsigned r = 0; r < count; ++r) {
                const auto& item = record(r);
                if (seen[item.key] != item.originalBanks) {
                    result = Result::wrongOwner;
                    return;
                }
                for (unsigned i = 0; i < (item.mirror ? 2u : 1u); ++i) {
                    auto previous = item.sizes[item.target ^ i];
                    needed += (item.payload->size() + 1023) / 1024;
                    if (previous <= maxRecord)
                        needed -= static_cast<std::int64_t>((previous + 1023) / 1024);
                }
            }
            if (in.freeSpaceKB < needed) {
                result = Result::noSpace;
                cb.result = SYS_SAVE_CALLBACK_RESULT_NO_SPACE_LEFT;
                cb.missingSpaceKB = static_cast<s32>(needed - in.freeSpaceKB);
                return;
            }
#ifdef BARONY_PS3_STORAGE_PROBE
            std::strcpy(in.getParam.title, fixtureTitle);
            std::strcpy(in.getParam.subtitle, "Disposable test");
            std::strcpy(in.getParam.detail, "Synthetic storage checks, no playable characters");
#elif defined(BARONY_NATIVE_GAME)
            std::strcpy(in.getParam.title, gameTitle);
            std::strcpy(in.getParam.subtitle, subtitle);
            std::strcpy(in.getParam.detail, marker);
#else
            std::strcpy(in.getParam.title, "Barony");
            std::strcpy(in.getParam.subtitle, "Player profile");
            std::strcpy(in.getParam.detail, "Saved games, settings, achievements and scores");
#endif
            std::memcpy(in.getParam.listParameter, owner, sizeof(owner));
            out.setParam = &in.getParam;
        } else if (in.isNew) {
            // AutoLoad cannot continue a new directory without PARAM.SFO.
            // End at the status callback with the documented no-data
            // result. A read must never initialize the profile.
            noDirectory = true;
            cb.result = SYS_SAVE_CALLBACK_RESULT_NOT_FOUND;
            BNY_SAVE_TRACE("load absent, returning NOT_FOUND\n");
            return;
        } else {
            // A successful load with a complete listing and no such key has
            // nothing to transfer. Some services need no file callback on
            // first use. An error or cancellation still overrides success.
            bool presentFile = false;
            for (unsigned r = 0; r < count; ++r) presentFile |= present[record(r).key] != 0;
            if (!presentFile || oversized) {
                result = Result::ok;
                finished = true;
            }
        }
        cb.result = SYS_SAVE_CALLBACK_RESULT_CONTINUE;
    }

    void file(sysSaveCallbackResult& cb, sysSaveFileIn& in, sysSaveFileOut& out) {
        out = {};
        if (expected && expected != in.previousOperationResultSize) {
            result = Result::verification;
            cb.result = SYS_SAVE_CALLBACK_RESULT_ERROR;
            return;
        }
        while (!oversized && next < 2 * count) {
            auto& item = record(next / 2);
            unsigned index = next++ % 2;
            unsigned bank = index ^ item.target;
            if (item.payload && index && !item.mirror) continue;
            auto& data = item.payload ? *item.payload : (*item.readback)[bank];
            if (data.size() < headerSize) continue;
            out.fileType = SYS_SAVE_FILETYPE_STANDARD_FILE;
            out.fileOperation = payload ? SYS_SAVE_FILE_OPERATION_WRITE : SYS_SAVE_FILE_OPERATION_READ;
            out.filename = item.names[bank].data();
            expected = out.size = out.bufferSize = static_cast<u32>(data.size());
#ifdef BARONY_PS3_STORAGE_PROBE
            // Only the inactive SP99 bank is shortened. Journal::commit
            // must notice on readback and leave the previous bank usable.
            if (payload && key == 99 && !mirror && injected.load() == Fault::torn)
                expected = out.size = out.bufferSize = headerSize / 2;
#endif
            out.buffer = const_cast<std::uint8_t*>(data.data());
            cb.result = SYS_SAVE_CALLBACK_RESULT_CONTINUE;
            return;
        }
        result = Result::ok;
        finished = true;
        cb.result = SYS_SAVE_CALLBACK_RESULT_DONE;
    }

    static void onStatus(sysSaveCallbackResult* cb, sysSaveStatusIn* in, sysSaveStatusOut* out) {
        BNY_SAVE_TRACE("status new=%u files=%u total=%u\n", unsigned(in->isNew),
            unsigned(in->numFiles), unsigned(in->totalFiles));
        if (!cb->user_data) { cb->result = SYS_SAVE_CALLBACK_RESULT_ERROR; return; }
        auto& self = *static_cast<Request*>(cb->user_data);
        try { self.status(*cb, *in, *out); }
        catch (...) {
            self.result = Result::noMemory;
            cb->result = SYS_SAVE_CALLBACK_RESULT_ERROR;
        }
    }
    static void onFile(sysSaveCallbackResult* cb, sysSaveFileIn* in, sysSaveFileOut* out) {
        if (!cb->user_data) { cb->result = SYS_SAVE_CALLBACK_RESULT_ERROR; return; }
        auto& self = *static_cast<Request*>(cb->user_data);
        if (!self.next) BNY_SAVE_TRACE("first file key=%u\n", unsigned(self.key));
        self.file(*cb, *in, *out);
    }
    void invoke(sys_mem_container_t container) {
        // One blocking service request at a time. Keep the fixed 23 KiB
        // listing off both the general heap and the worker's small stack.
        static sysSaveFileStatus listing[maxFiles];
        std::memset(listing, 0, sizeof(listing));
        sysSaveBufferSettings settings{};
        settings.maxFiles = maxFiles;
        settings.bufferSize = sizeof(listing);
        settings.buffer = listing;
        const auto op = payload ? sysSaveAutoSave2 : sysSaveAutoLoad2;
        BNY_SAVE_TRACE("invoke %s key=%u\n", payload ? "save" : "load", unsigned(key));
        const u32 code = static_cast<u32>(op(SYS_SAVE_CURRENT_VERSION, directory,
            SYS_SAVE_ERROR_DIALOG_NONE, &settings, onStatus, onFile, container, this));
        BNY_SAVE_TRACE("service rc=%08x finished=%u\n", unsigned(code), unsigned(finished));
        // Only accept a missing directory if this callback requested it
        // after a complete, empty listing. Other errors stay failures.
        if (noDirectory && code == SYS_SAVE_RETURN_ERROR_CALLBACK) result = Result::ok;
        else if (code == SYS_SAVE_RETURN_ERROR_NO_SPACE_LEFT) result = Result::noSpace;
        else if (code == SYS_SAVE_RETURN_ERROR_CORRUPTED) result = Result::corrupt;
        else if (code == SYS_SAVE_RETURN_ERROR_ALREADY_IN_USE) result = Result::busy;
        else if ((code != SYS_SAVE_RETURN_DONE || !finished) && result == Result::ok)
            result = Result::io;
        if (result != Result::ok)
            std::printf("[storage] %s slot %u rc=%08x %s\n", payload ? "write" : "read",
                key, static_cast<unsigned>(code), description(result));
    }

#ifndef BARONY_SAVEDATA_TEST
    static void worker(void* arg) {
        auto& self = *static_cast<Request*>(arg);
        BNY_SAVE_TRACE("worker start\n");
        // Retry a failed boot reservation. Standalone callers without a
        // registered pump still release their temporary container here.
        if (!reserveSaveMemory()) self.result = Result::noMemory;
        else {
            self.invoke(saveContainer);
            if (!pump && !releaseSaveMemory()) self.result = Result::io;
        }
        BNY_SAVE_TRACE("worker exit %s\n", description(self.result));
        self.stopped.store(true, std::memory_order_release);
        sysThreadExit(0);
    }
#endif
    Result run() {
#ifdef BARONY_NATIVE_GAME
        if (accessMode == Access::closed) return Result::wrongOwner;
        ++(payload ? gameWrites : gameLoads);
#endif
        // libsysutil provides the import stubs. The savedata service is a
        // separate system module, possibly loaded already by the launcher.
        BNY_SAVE_TRACE("module query\n");
        const auto loaded = sysModuleIsLoaded(SYSMODULE_SAVEDATA);
        BNY_SAVE_TRACE("module query rc=%08x\n", unsigned(loaded));
        if (loaded != SYSMODULE_LOADED) {
            const auto code = static_cast<u32>(sysModuleLoad(SYSMODULE_SAVEDATA));
            BNY_SAVE_TRACE("module load rc=%08x\n", unsigned(code));
            if (code != SYSMODULE_OK && code != SYSMODULE_ERR_DUPLICATE) {
                std::printf("[storage] savedata module rc=%08x\n", static_cast<unsigned>(code));
                return Result::io;
            }
        }
#ifdef BARONY_SAVEDATA_TEST
        invoke(0);
#else
        char title[] = "BaronySave";
        sys_ppu_thread_t thread;
        const auto created = sysThreadCreate(&thread, worker, this, 1002, 128 * 1024, THREAD_JOINABLE, title);
        BNY_SAVE_TRACE("thread rc=%08x\n", unsigned(created));
        if (created) {
            std::printf("[storage] cannot start savedata worker rc=%08x\n", unsigned(created));
            return Result::noMemory;
        }
        // During async initialization the main thread owns system
        // callbacks and draws its own loading screen.
        sys_ppu_thread_t self = 0;
        const bool foreground = !pump ||
            (mainThreadKnown && sysThreadGetId(&self) == 0 && self == mainThread);
        auto next = sysGetSystemTime() + 250000;
        bool enabled = foreground && pump;
        while (!stopped.load(std::memory_order_acquire)) {
            if (foreground) sysUtilCheckCallback();
            // Request storage remains alive until the job exits even if a
            // presentation callback fails. Never unwind a live worker.
            if (enabled && sysGetSystemTime() >= next) {
                try { pump(payload != nullptr); }
                catch (...) { enabled = false; }
                next = sysGetSystemTime() + 125000;
            }
            sysUsleep(1000);
        }
        u64 code = 1;
        if (sysThreadJoin(thread, &code) || code) return Result::io;
        BNY_SAVE_TRACE("joined key=%u result=%s\n", unsigned(key), description(result));
#endif
#ifdef BARONY_NATIVE_GAME
        if (payload && result == Result::ok) accessMode = Access::existing;
#endif
        return result;
    }
};

class ProfileDevice final : public Device {
    // The game probes 100 slots per menu. An authoritative directory listing
    // from the previous read can answer absent slots without 100 sysutil jobs.
    std::array<unsigned char, keyCount> present{};
    Revisions revisions{};
    bool indexed = false;
    bool mayContain(Key key) override { return !indexed || present[key]; }
    Result fetch(Key key, Pair& pair) override {
        if (indexed && !present[key]) return Result::ok;
        Request query(key);
        query.readback = &pair;
        return load(query);
    }
    Result load(Request& query) {
        query.revisions = &revisions;
        auto result = query.run();
        // A successful native fetch lists all banks. Never retain a
        // payload snapshot contradicted by the new directory metadata.
        if (indexed && result == Result::ok && (query.changed || present != query.present))
            discardCachedReads();
        indexed = result == Result::ok;
        if (indexed) present = query.present;
        return result;
    }
    Result play(ProgressRecord& tutorial, ProgressRecord& character) override {
        // Use the existing complete listing and the same SP then MP order as
        // anySaveFileExists. An empty directory costs no additional request.
        if (!indexed || (tutorial.key != 207 && tutorial.key != 208)) return Result::invalidPath;
        Key first = 0;
        while (first < 200 && !present[first]) ++first;
        if (first == 200) return Result::ok;
        // The tutorial would otherwise be fetched on this same worker. Add
        // both banks of one small candidate, keeping the normal grouped
        // transfer limit and status/ownership checks. No additional writes.
        character.key = first;
        Request query(tutorial.key);
        query.readback = &tutorial.banks;
        query.grouped = true;
        query.count = 2;
        query.extra[0] = Transfer(first);
        query.extra[0].readback = &character.banks;
        const auto status = load(query);
        return status == Result::ok && query.oversized ? Result::invalidSize : status;
    }
    Result progress(ProgressGroup& group, bool writing) override {
        Request query(badKey);
        query.count = 0;
        query.grouped = true;
        bool exists = false;
        for (auto& file : group) {
            if (!file.value || (writing && file.next.empty())) continue;
            if (file.key < 203 || file.key > 206 || file.target > 1) return Result::invalidPath;
            auto& item = query.record(query.count++);
            item = Transfer(file.key);
            if (writing) {
                item.payload = &file.next;
                item.target = file.target;
                item.originalBanks = present[file.key];
                item.prior = revisions[file.key].data();
            } else {
                item.readback = &file.banks;
                exists |= present[file.key] != 0;
            }
        }
        if (!query.count) return Result::invalidPath;
        if (writing) {
            indexed = false;
            return query.run();
        }
        if (indexed && !exists) return Result::ok;
        const auto status = load(query);
        return status == Result::ok && query.oversized ? Result::invalidSize : status;
    }
    Result store(Key key, unsigned bank, const Bytes& record, bool mirror) override {
        indexed = false;
        Request save(key);
        save.payload = &record;
        save.originalBanks = present[key];
        save.target = bank;
        save.mirror = mirror;
        return save.run();
    }
};
#endif
} // namespace

Device& device() {
    static ProfileDevice instance;
    return instance;
}
} // namespace detail

#ifdef BARONY_NATIVE_GAME
bool nativeGame(bool finishing, const char* scenario, const char* runId, unsigned seed,
        void (*stage)(const char*, bool, const char*)) {
    using namespace detail;
    const char* label = finishing ? "native_slot" : "native_profile";
    auto fail = [&](Result error) {
        accessMode = Access::closed;
        if (stage) stage(label, false, description(error));
        return false;
    };
    const bool resume = scenario && !std::strcmp(scenario, "nativereload");
    const bool death = scenario && !std::strcmp(scenario, "nativedeath");
    if (!stage || !scenario || (!resume && !death && std::strcmp(scenario, "nativesave")) ||
            !validId(origin) || !validId(runId) || !seed || seed > 0x7fffffffu ||
            resume == !std::strcmp(runId, origin)) return fail(Result::wrongOwner);
    char identity[sizeof(marker)];
    std::snprintf(identity, sizeof(identity), "Barony Debug game v1 run=%s seed=%u", origin, seed);
    if (!finishing) {
        if (accessMode != Access::closed) return fail(Result::wrongOwner);
        std::snprintf(directory, sizeof(directory), "BNYD30001-G%s", origin);
        for (char& c : directory) if (c >= 'a' && c <= 'f') c -= 'a' - 'A';
        std::strcpy(marker, identity);
        gameLoads = gameWrites = 0;
        accessMode = resume ? Access::existing : Access::fresh;
    } else if (accessMode != Access::existing || std::strcmp(marker, identity)) {
        return fail(Result::wrongOwner);
    }
    // Avoid both the menu's negative listing and the hot payload cache.
    // A complete system read is required at each process boundary.
    Pair pair;
    Request request(0);
    request.readback = &pair;
    auto status = request.run();
    if (status != Result::ok) return fail(status);
    char slot[112] = "bytes=0 generation=0 crc=0 stamp=0";
    if (finishing || resume) {
        status = inspectNativeSlot(pair, slot, sizeof(slot), death);
        if (status != Result::ok) return fail(status);
    } else if (!request.noDirectory) return fail(Result::wrongOwner);
    char evidence[192];
    std::snprintf(evidence, sizeof(evidence), "origin=%s %s loads=%u stores=%u",
        origin, slot, gameLoads, gameWrites);
    if (finishing) accessMode = Access::closed;
    stage(label, true, evidence);
    return true;
}
#endif
} // namespace barony::storage
