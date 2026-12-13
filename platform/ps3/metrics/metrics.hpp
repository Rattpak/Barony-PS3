#pragma once

#include <stdint.h>
#include "../gpu/gpu.hpp"
#if !defined(NDEBUG) || defined(BARONY_METRICS_TEST)
#include <stdio.h>
#include <string.h>
#ifdef __PPU__
#include <sys/process.h>
#include <sys/systime.h>
#endif
#endif

namespace barony::metrics {
enum class Phase : uint32_t { Loading, Menu, Active, Quiet, Combat, Late, Paused, Capture };
using Emit = void (*)(const char *);

#if !defined(NDEBUG) || defined(BARONY_METRICS_TEST)
namespace detail {
// Exact unsigned fields, independent of CPU byte order. Keep batches below
// the observed 238-byte TTY fragment boundary. No per-frame formatting, dynamic storage or file calls.
constexpr uint32_t maxFrames = 240000; // over an hour at 60 Hz
constexpr uint32_t maxBytes = 24u << 20;
// The active soak excludes boot, menus and loading from the one-hour
// clock. Keep those frames too. Storage is streamed, never preallocated.
constexpr uint32_t soakFrames = 480000;
constexpr uint32_t soakBytes = 48u << 20;
inline bool extended(const char* scenario) { return scenario && !strcmp(scenario, "soak"); }
constexpr unsigned batch = 2;
constexpr unsigned bytesPerFrame = 60;
constexpr unsigned charsPerFrame = bytesPerFrame / 3 * 4;
// Prefix, longest owner, 32-bit decimal start, separator and newline.
static_assert(sizeof("BNY_METRICS 1  frames 4294967295 \n") - 1 + 40 +
              batch * charsPerFrame < 238, "frame record could fragment");
struct Memory { uint32_t total, available; };
struct Sample {
    uint64_t now;
    uint32_t tick;
    gpu::Stats stats;
    Memory memory;
};
inline bool token(const char *value, size_t max)
{
    if (!value || !*value) return false;
    for (size_t i=0; value[i]; ++i)
        if (i>=max || value[i]<'!' || value[i]>'~') return false;
    return true;
}

class Recorder {
    char owner[41]{};
    char encoded[batch*charsPerFrame+1]{};
    Emit emit=nullptr;
    Sample last{};
    uint32_t sampled=0, pending=0, dropped=0, limit=0, emittedBytes=0, byteLimit=0;
    void flush()
    {
        if (!pending) return;
        char line[512];
        encoded[pending*charsPerFrame]=0;
        const int length=snprintf(line,sizeof(line),"BNY_METRICS 1 %s frames %u %s\n",owner,
                                  sampled-pending+1,encoded);
        // A sustained series of stalls can flush every single frame. Bound
        // that case too and reserve 1024 bytes for the header and footer.
        if (length>0 && length<int(sizeof(line)) && emittedBytes+length<=byteLimit-1024) {
            emit(line);
            emittedBytes+=length;
        } else {
            sampled-=pending;
            dropped+=pending;
            limit=sampled;
        }
        pending=0;
    }
public:
    bool begin(const char *run, const char *build, const char *scenario, unsigned seed,
               Emit sink, const char *settings, int w, int h, const Sample &initial,
               uint32_t cap=maxFrames)
    {
        if (emit || !sink || !token(run,40) || !token(build,80) || !token(scenario,60) ||
            !token(settings,120) || w<1 || h<1 || !cap ||
            cap>(extended(scenario) ? soakFrames : maxFrames)) return false;
        strcpy(owner,run);
        emit=sink;
        sampled=pending=dropped=emittedBytes=0;
        limit=cap;
        byteLimit=extended(scenario) ? soakBytes : maxBytes;
        last=initial;
        const auto &g=initial.stats;
        char line[512];
        snprintf(line,sizeof(line),"BNY_METRICS 1 %s start %s %s %u %u %d %d %u %u %u %u %s\n",
                 owner,build,scenario,seed,initial.tick,w,h,initial.memory.total,
                 initial.memory.available,g.localCapacity,g.localBytes,settings);
        emit(line);
        return true;
    }
    bool active() const { return emit!=nullptr; }
    uint32_t frameNumber() const { return active() && !dropped ? sampled : 0; }
    void push(Phase phase,const Sample &now)
    {
        if (!emit) return;
        if (sampled>=limit) { if (dropped<UINT32_MAX) ++dropped; return; }
        const auto &g=now.stats, &prev=last.stats;
        const uint64_t us=now.now-last.now, wait=g.waitUs-prev.waitUs;
        const uint32_t words[]={
            uint32_t(phase),uint32_t(us>>32),uint32_t(us),uint32_t(wait>>32),uint32_t(wait),
            now.tick,g.draws-prev.draws,g.triangles-prev.triangles,g.uploads-prev.uploads,
            g.waits-prev.waits,g.failures-prev.failures,g.textureBytes,g.peakTextureBytes,
            g.localBytes,now.memory.total ? now.memory.available : UINT32_MAX
        };
        static_assert(sizeof(words)==bytesPerFrame);
        constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        auto *out=encoded+pending*charsPerFrame;
        uint32_t bits=0;
        unsigned used=0;
        for (auto word:words) {
            for (int shift=24;shift>=0;shift-=8) {
                bits=(bits<<8)|((word>>shift)&255);
                used+=8;
                if (used>=6) { used-=6; *out++=alphabet[(bits>>used)&63]; }
                if (used>=6) { used-=6; *out++=alphabet[(bits>>used)&63]; }
            }
        }
        last=now;
        ++sampled;
        if (++pending==batch || sampled==limit || us>=100000) flush();
    }
    void finish()
    {
        if (!emit) return;
        flush();
        char line[128];
        snprintf(line,sizeof(line),"BNY_METRICS 1 %s end %u %u\n",owner,sampled,dropped);
        emit(line);
        emit=nullptr;
    }
};

#ifdef __PPU__
inline Recorder recorder;
inline int query(Memory *memory)
{
    // Same LV2 user memory query as the standalone diagnostic shell.
    lv2syscall1(352,(u64)memory);
    return_to_user_prog(s32);
}
inline Sample snapshot(uint32_t tick)
{
    Sample sample{uint64_t(sysGetSystemTime()),tick,gpu::stats(),{}};
    if (query(&sample.memory)) sample.memory={0,UINT32_MAX};
    return sample;
}
#endif
} // namespace detail
#endif

#if defined(__PPU__) && !defined(NDEBUG)
// Call on the presenting thread only. A phase labels the elapsed interval
// ending at this successful presentation. Pass actual simulation ticks.
inline bool start(const char *run,const char *build,const char *scenario,unsigned seed,
                  uint32_t tick,Emit emit,const char *settings="unspecified")
{
    return detail::recorder.begin(run,build,scenario,seed,emit,settings,
                                  gpu::width(),gpu::height(),detail::snapshot(tick),
                                  detail::extended(scenario) ? detail::soakFrames : detail::maxFrames);
}
inline void frame(Phase phase,uint32_t tick)
{
    if (detail::recorder.active()) detail::recorder.push(phase,detail::snapshot(tick));
}
inline void finish() { detail::recorder.finish(); }
#else
inline bool start(const char *,const char *,const char *,unsigned,uint32_t,Emit,
                  const char * = "unspecified") { return false; }
inline void frame(Phase,uint32_t) {}
inline void finish() {}
#endif
} // namespace barony::metrics
