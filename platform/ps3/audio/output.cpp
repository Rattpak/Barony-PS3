#include "output.hpp"
#include "limiter.hpp"
#include <audio/audio.h>
#include <sys/thread.h>
#include <sys/systime.h>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace barony::audio {
namespace {
constexpr unsigned frames = AUDIO_BLOCK_SAMPLES;
constexpr unsigned samples = frames * 2;
constexpr unsigned blocks = AUDIO_BLOCK_8;
constexpr unsigned blockUs = frames * 1000000u / 48000u;
constexpr unsigned blockBytes = samples * sizeof(float);

struct Output {
    audioPortConfig config{};
    sys_event_queue_t queue{};
    sys_ipc_key_t key{};
    sys_ppu_thread_t thread{};
    u32 port{};
    bool initialized{}, opened{}, queued{}, registered{}, playing{}, joinedNeeded{};
    std::atomic<unsigned> stop{0}, written{0}, missed{0};
    void (*render)(float*, unsigned) = nullptr;

    float* block(unsigned index) {
        return reinterpret_cast<float*>(uintptr_t(config.audioDataStart)) + (index % blocks)*samples;
    }
    void close() {
        stop.store(1);
        if (joinedNeeded) {
            u64 status = 0;
            if (sysThreadJoin(thread, &status)) return; // never unmap a live worker's ring
            joinedNeeded = false;
        }
        if (playing) audioPortStop(port);
        if (registered) audioRemoveNotifyEventQueue(key);
        if (opened) audioPortClose(port);
        if (queued) sysEventQueueDestroy(queue, 0);
        if (initialized) audioQuit();
        initialized = opened = queued = registered = playing = false;
        render = nullptr;
    }
    static void worker(void* data) {
        auto& out = *static_cast<Output*>(data);
        const auto* cursor = reinterpret_cast<const volatile u64*>(uintptr_t(out.config.readIndex));
        alignas(128) float scratch[samples];
        StereoLimiter<frames> limiter;
        unsigned previous = blocks;
        u64 last = 0;
        while (!out.stop.load()) {
            sys_event_t event;
            const int rc = sysEventQueueReceive(out.queue, &event, 40000);
            if (out.stop.load()) break;
            if (rc) {
                out.missed.fetch_add(1);
                sysUsleep(1000);
                continue;
            }
            const u64 start = sysGetSystemTime();
            const u64 current = *cursor;
            if (current >= blocks) {
                out.missed.fetch_add(1);
                continue;
            }
            const unsigned index = unsigned(current);
            if (previous < blocks) {
                unsigned advance = (index + blocks - previous) % blocks;
                if (!advance && start-last < blocks*blockUs/2) continue;
                if (!advance) advance = blocks;
                if (advance > 1) out.missed.fetch_add(advance-1);
            }
            previous = index;
            last = start;
            // The shell's validated lead is two blocks. Silence consumed
            // storage before its next lap, including after delayed wakeups.
            std::memset(out.block(index+blocks-1), 0, blockBytes);
            std::memset(out.block(index+2), 0, blockBytes);
            std::memset(scratch, 0, blockBytes);
            out.render(scratch, frames);
            limiter.process(scratch);
            if (out.stop.load()) break;
            if (sysGetSystemTime()-start >= blockUs || *cursor != current) {
                out.missed.fetch_add(1);
                continue;
            }
            std::memcpy(out.block(index+2), scratch, blockBytes);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            out.written.fetch_add(1);
        }
        sysThreadExit(0);
    }
    bool open() {
        if (audioInit()) return false;
        initialized = true;
        audioPortParam params{};
        params.numChannels = AUDIO_PORT_2CH;
        params.numBlocks = blocks;
        params.attrib = AUDIO_PORT_INITLEVEL;
        params.level = 1.f;
        if (audioPortOpen(&params, &port)) return false;
        opened = true;
        if (audioGetPortConfig(port, &config) || config.channelCount != 2 ||
            config.numBlocks != blocks || !config.audioDataStart || !config.readIndex ||
            config.portSize < blockBytes*blocks) return false;
        std::memset(block(0), 0, blockBytes*blocks);
        if (audioCreateNotifyEventQueue(&queue, &key)) return false;
        queued = true;
        if (audioSetNotifyEventQueue(key)) return false;
        registered = true;
        if (sysEventQueueDrain(queue) || audioPortStart(port)) return false;
        playing = true;
        // Lower numeric priority runs before the 1001 main thread.
        char name[] = "BaronyAudio";
        if (sysThreadCreate(&thread, worker, this, 900, 128*1024, THREAD_JOINABLE, name))
            return false;
        joinedNeeded = true;
        return true;
    }
} output;
}

bool startOutput(void (*render)(float*, unsigned)) {
    if (!render || output.initialized) return false;
    output.render = render;
    output.stop.store(0);
    output.written.store(0);
    output.missed.store(0);
    if (output.open()) return true;
    output.close();
    return false;
}
void stopOutput() { output.close(); }
unsigned outputBlocks() { return output.written.load(); }
unsigned underruns() { return output.missed.load(); }
}
