// PPU control flow compiled by test_storage_wait.py with real C++ host
// threads. Virtual microseconds control worker completion deterministically.
#include "profile.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <thread>
#include <vector>

using u32 = std::uint32_t;
using u64 = std::uint64_t;
using sys_ppu_thread_t = std::size_t;
using sys_mem_container_t = unsigned;
constexpr int THREAD_JOINABLE = 1;
constexpr int SYSMODULE_SAVEDATA = 0x33;
constexpr int SYSMODULE_LOADED = 0, SYSMODULE_OK = 0, SYSMODULE_ERR_DUPLICATE = 1;
const auto foregroundId = std::this_thread::get_id();
const std::hash<std::thread::id> threadId;
bool loaded = false;
bool quit = false, failed = false, deathCamera = false;

struct Trial {
    const u64 duration;
    const bool writing;
    u64 elapsed = 0;
    u64 quitAt = 0;
    std::promise<void> release, stopped;
    std::thread worker;
    unsigned callbacks = 0, services = 0, exits = 0, joins = 0;
    unsigned copies = 0, cells = 0, highlighted = 0, failures = 0, attempts = 0;
    int displayHeight = 0;
    bool offscreen = false, presentError = false, idError = false, containerError = false;
    std::vector<u64> presented;
    Trial(u64 ms, bool save = false) : duration(ms * 1000), writing(save) {}
};
Trial* trial;

int sysModuleIsLoaded(int id) { assert(id == SYSMODULE_SAVEDATA); return loaded ? 0 : -1; }
int sysModuleLoad(int id) { assert(id == SYSMODULE_SAVEDATA); loaded = true; return 0; }
int sysThreadGetId(sys_ppu_thread_t* id) {
    *id = threadId(std::this_thread::get_id());
    return trial && trial->idError ? -1 : 0;
}
int sysThreadCreate(sys_ppu_thread_t* id, void(*fn)(void*), void* arg, int, int stack,
                    int flags, const char*) {
    assert(flags == THREAD_JOINABLE && stack == 128 * 1024);
    trial->worker = std::thread([fn, arg] {
        trial->release.get_future().wait();
        fn(arg);
        trial->stopped.set_value();
    });
    *id = threadId(trial->worker.get_id());
    return 0;
}
void sysThreadExit(u64 code) {
    assert(code == 0 && std::this_thread::get_id() != foregroundId);
    ++trial->exits;
}
int sysThreadJoin(sys_ppu_thread_t id, u64* code) {
    assert(id == threadId(trial->worker.get_id()));
    trial->worker.join();
    ++trial->joins;
    *code = 0;
    return 0;
}
constexpr unsigned workspace = 5 * 1024 * 1024;
unsigned freeXdr = workspace, attempts = 0, releases = 0;
bool held = false;
int sysMemContainerCreate(unsigned* container, unsigned bytes) {
    assert(bytes == workspace && !held);
    ++attempts;
    if (freeXdr < bytes) return -1;
    held = true;
    freeXdr -= bytes;
    *container = 17;
    return 0;
}
int sysMemContainerDestroy(unsigned container) {
    assert(container == 17 && held);
    ++releases;
    held = false;
    freeXdr += workspace;
    return 0;
}
u64 sysGetSystemTime() { return trial->elapsed; }
void sysUsleep(unsigned us) {
    trial->elapsed += us;
    assert(trial->elapsed <= trial->duration);
    if (trial->elapsed == trial->duration) {
        trial->release.set_value();
        trial->stopped.get_future().wait();
    }
}
void sysUtilCheckCallback() {
    assert(std::this_thread::get_id() == foregroundId);
    if (trial->quitAt && trial->elapsed >= trial->quitAt) quit = true;
    ++trial->callbacks;
}

namespace barony::storage {
#define BNY_SAVE_TRACE(...) ((void)0)
bool busy = false;
Result drainTitleWrites() noexcept { return busy ? Result::busy : Result::ok; }
#include "pump.inc"
struct Request {
    const bool* payload = trial->writing ? &trial->writing : nullptr;
    Result result = Result::io;
    std::atomic<bool> stopped{false};
    void invoke(unsigned container) {
        assert(held && container == 17 && std::this_thread::get_id() != foregroundId);
        ++trial->services;
        result = Result::ok;
    }
#include "worker.inc"
};
}

namespace gpu {
struct State {
    struct Rect { int x, y, w, h; };
    bool scissorEnabled = false;
    Rect scissor{};
};
int width() { return trial->displayHeight ? 640 : trial->writing ? 1920 : 1280; }
int height() { return trial->displayHeight ? trial->displayHeight : trial->writing ? 1080 : 720; }
bool betweenFrames() {
    assert(std::this_thread::get_id() == foregroundId);
    return !trial->offscreen;
}
bool repeatFrame() {
    assert(betweenFrames() && trial->copies == trial->presented.size());
    ++trial->copies;
    trial->cells = trial->highlighted = 0;
    return true;
}
bool clear(State state, u32 color, bool rgb, bool depth) {
    assert(rgb && !depth && !trial->offscreen && state.scissorEnabled);
    const auto& r = state.scissor;
    assert(r.x >= width()*2/3 && r.y >= height()*4/5);
    assert(r.w > 0 && r.h > 0 && r.x + r.w <= width() && r.y + r.h <= height());
    if (color == 0xffffebae) {
        assert(trial->cells == 4 + (trial->elapsed / 125000) % 8);
        ++trial->highlighted;
    }
    ++trial->cells;
    return true;
}
bool overlay(int x, int y, int scale, const char* label, u32) {
    assert(!std::strcmp(label, trial->writing ? "Saving" : "Loading"));
    assert(x > width()*2/3 && y > height()*4/5 && scale > 0);
    assert(x + int(std::strlen(label))*6*scale < width() && y + 7*scale < height());
    return true;
}
bool present() {
    assert(trial->cells == 12 && trial->highlighted == 1 && trial->copies == trial->presented.size()+1);
    trial->presented.push_back(trial->elapsed);
    return !trial->presentError;
}
}

void milestone(const char* name, bool success) {
    assert(!std::strcmp(name, "profileFrame") && !success);
    ++trial->failures;
    failed = true;
}
#include "draw.inc"

using namespace barony::storage;
void execute(Trial& test) {
    trial = &test;
    const auto result = Request{}.run();
    trial = nullptr;
    assert(result == (test.containerError ? Result::noMemory : Result::ok));
    assert(test.joins == 1 && test.exits == 1);
    assert(test.services == unsigned(!test.containerError));
    assert(test.elapsed == test.duration);
}
void throwingPump(bool) { ++trial->attempts; throw 1; }

int main() {
    setWaitPump(profileWait);
    // Mimic late gameplay on the Swamp floor. Free LV2 pages are below
    // the service requirement, even across a complete save and readback.
    assert(held && !freeXdr && attempts == 1 && !releases);
    freeXdr = 280 * 1024;
    Trial async(750);
    std::thread background(execute, std::ref(async));
    background.join();
    assert(loaded && !async.callbacks && async.presented.empty());
    // A registration failure must not make every caller a foreground
    // thread or accidentally retain a previous registration.
    Trial unknown(500), stillUnknown(500);
    trial = &unknown;
    unknown.idError = true;
    setWaitPump(profileWait);
    unknown.idError = false;
    trial = nullptr;
    std::thread noOwner(execute, std::ref(unknown));
    noOwner.join();
    execute(stillUnknown);
    assert(!unknown.callbacks && unknown.presented.empty());
    assert(!stillUnknown.callbacks && stillUnknown.presented.empty());
    setWaitPump(profileWait);
    Trial quick(249), read(660), save(376, true);
    execute(quick);
    execute(read);
    execute(save);
    assert(quick.callbacks == 249 && quick.presented.empty());
    assert(read.callbacks == 660 && read.presented == std::vector<u64>({250000,375000,500000,625000}));
    assert(save.callbacks == 376 && save.presented == std::vector<u64>({250000,375000}));
    Trial small(1250);
    small.displayHeight = 480;
    execute(small);
    assert(small.copies == 8);
    Trial graveRead(700), graveWrite(500,true);
    deathCamera = true;
    execute(graveRead);
    execute(graveWrite);
    deathCamera = false;
    assert(!graveRead.copies && !graveWrite.copies && graveRead.callbacks == 700 && graveWrite.callbacks == 500);
    Trial offscreen(600), badId(600), exit(600), broken(600), throwing(600);
    offscreen.offscreen = badId.idError = broken.presentError = true;
    execute(offscreen);
    execute(badId);
    exit.quitAt = 350000;
    execute(exit);
    assert(quit && exit.presented == std::vector<u64>({250000}) && exit.callbacks == 600);
    quit = false;
    assert(offscreen.presented.empty() && offscreen.callbacks == 600);
    assert(badId.presented.empty() && !badId.callbacks);
    execute(broken);
    assert(broken.presented.size() == 1 && broken.failures == 1 && failed);
    setWaitPump(throwingPump);
    execute(throwing);
    assert(throwing.attempts == 1 && throwing.callbacks == 600);
    assert(held && attempts == 1 && !releases && freeXdr == 280 * 1024);
    busy = true;
    setWaitPump(nullptr);
    assert(held && !releases);
    busy = false;
    setWaitPump(nullptr);
    assert(!held && releases == 1 && freeXdr == workspace + 280 * 1024);
    setWaitPump(nullptr);
    assert(releases == 1);

    // A boot failure cannot feed an invalid handle to sysSave. A later
    // successful retry keeps the reservation until the pump is detached.
    freeXdr = 0;
    setWaitPump(profileWait);
    assert(!held && attempts == 2);
    Trial allocation(100, true);
    allocation.containerError = true;
    execute(allocation);
    assert(!held && attempts == 3);
    freeXdr = workspace;
    Trial retry(100), writeAgain(100, true);
    execute(retry);
    execute(writeAgain);
    assert(held && attempts == 4 && !freeXdr);
    setWaitPump(nullptr);
    assert(!held && releases == 2 && freeXdr == workspace);
    Trial detached(500);
    execute(detached);
    assert(detached.presented.empty() && detached.callbacks == 500);
    assert(!held && attempts == 5 && releases == 3 && freeXdr == workspace);
    std::puts("PASS one boot reservation, read/write at 280 KiB free, drain, retry and detached cleanup");
    std::puts("PASS native wait loop, async first request, foreground 250/125 ms, GPU and worker cleanup");
}
