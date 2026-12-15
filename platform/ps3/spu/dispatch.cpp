#include "dispatch.hpp"
#include "abi.h"
#ifdef BARONY_PS3_DEVTOOL
#include "voxel.h"
#include "timing.hpp"
#endif
#include <sys/spu.h>
#include <sys/systime.h>
#include <cstdio>
#include <cstring>

extern "C" const unsigned char barony_spu[];

namespace barony::spu {
namespace {
static_assert(sizeof(BaronySpuJob) == 16 + BARONY_SPU_PARAMS, "PPU command ABI");

// A timed-out job may still be running. Its entire DMA address space stays
// valid for the life of the game, even if shutdown must abandon the group.
alignas(128) unsigned char source[inputBytes];
alignas(128) unsigned char result[outputBytes];
alignas(128) BaronySpuMailbox mailbox;
auto& command = mailbox.command;
auto& reply = mailbox.reply;

sysSpuImage image;
sys_spu_group_t group;
sys_spu_thread_t worker;
bool attempted, running, enabled, pending;
uint32_t ticket;
unsigned completed;
#ifdef BARONY_PS3_DEVTOOL
Timing timing;
uint64_t frequency;

// Called only after acquiring the matching ticket, before reusing command.
void recordDuration()
{
    if (!timing.outstanding) return;
    int32_t kind;
    std::memcpy(&kind, command.params, sizeof kind);
    timing.complete(kind == BARONY_ROOF, reply[BARONY_SPU_TICKS], kind == BARONY_VOXEL);
}
#endif

bool check(const char* stage, int rc)
{
#ifndef NDEBUG
    if (rc) std::printf("BNY_SPU stage=%s rc=%08x\n", stage, unsigned(rc));
#else
    (void)stage;
#endif
    return rc == 0;
}

// Only startup and shutdown can sleep. The per-frame path checks one word
// in a dedicated cache line, with no polling traffic on an idle SPU.
bool handshake(uint32_t value)
{
    const auto begin = sysGetSystemTime();
    while (reply[0] != value) {
        if (sysGetSystemTime() - begin >= 100000) return false;
        sysUsleep(100);
    }
    __sync_synchronize();
    return true;
}
} // namespace

bool start()
{
    if (attempted) return enabled;
    attempted = true;
    if (!check("initialize", sysSpuInitialize(6, 0)) ||
        !check("import", sysSpuImageImport(&image, barony_spu, SPU_IMAGE_PROTECT))) return false;

    const char name[] = "Barony";
    sysSpuThreadGroupAttribute ga = { sizeof(name), name, SPU_THREAD_GROUP_TYPE_NORMAL, {0} };
    sysSpuThreadAttribute ta = { name, sizeof(name), SPU_THREAD_ATTR_NONE };
    sysSpuThreadArgument args = { uintptr_t(&mailbox), uintptr_t(source), uintptr_t(result), 0 };
    if (!check("create", sysSpuThreadGroupCreate(&group, 1, 100, &ga))) {
        sysSpuImageClose(&image);
        return false;
    }
    reply[0] = 1;
    __sync_synchronize();
    if (!check("thread", sysSpuThreadInitialize(&worker, group, 0, &image, &ta, &args)) ||
        !check("start", sysSpuThreadGroupStart(group))) {
        sysSpuThreadGroupDestroy(group);
        sysSpuImageClose(&image);
        return false;
    }
    running = true;
    if (!handshake(BARONY_SPU_BOOT)) {
        check("boot_timeout", -1);
        stop();
        return false;
    }
#ifdef BARONY_PS3_DEVTOOL
    frequency = sysGetTimebaseFrequency();
#endif
    enabled = true;
    return true;
}

void stop()
{
    enabled = pending = false;
    if (!running) return;
    running = false;
    // Do not enter a blocking join on an unresponsive thread. If termination
    // itself fails leave the group and image intact for process teardown.
    if (!check("stop", sysSpuThreadWriteSignal(worker, 0, BARONY_SPU_STOP)) ||
        !handshake(BARONY_SPU_STOP)) {
        if (!check("terminate", sysSpuThreadGroupTerminate(group, 0))) return;
    }
    u32 cause = 0, status = 0;
    if (!check("join", sysSpuThreadGroupJoin(group, &cause, &status))) return;
    if (!check("destroy", sysSpuThreadGroupDestroy(group))) return;
    check("close", sysSpuImageClose(&image));
}

bool ready()
{
    // Abandoned jobs keep the buffers until the SPU acknowledges the ticket.
    if (!enabled || pending || __atomic_load_n(reply, __ATOMIC_ACQUIRE) != ticket) return false;
#ifdef BARONY_PS3_DEVTOOL
    recordDuration();
#endif
    return true;
}

#ifdef BARONY_PS3_DEVTOOL
Window takeWindow()
{
    if (timing.outstanding && __atomic_load_n(reply, __ATOMIC_ACQUIRE) == ticket)
        recordDuration();
    return timing.take(enabled ? frequency : 0);
}
#endif

void* input() { return source; }
const void* output() { return result; }
unsigned jobs() { return completed; }

bool submit(unsigned count, unsigned inputStride, unsigned outputStride,
            const void* params, unsigned paramBytes)
{
    if (!ready() || !count || !inputStride || !outputStride ||
        ((inputStride | outputStride) & 15u) ||
        inputStride > BARONY_SPU_CHUNK || outputStride > BARONY_SPU_CHUNK ||
        count > inputBytes / inputStride || count > outputBytes / outputStride ||
        paramBytes > sizeof(command.params) || (paramBytes && !params)) return false;

    command.count = count;
    command.inputStride = inputStride;
    command.outputStride = outputStride;
    command.chunkCount = BARONY_SPU_CHUNK / (inputStride > outputStride ? inputStride : outputStride);
    if (paramBytes) std::memcpy(command.params, params, paramBytes);
    if (++ticket == BARONY_SPU_STOP) ticket = 1;
    reply[4] = 0;
    // Publish all writes to the DMA buffers before waking the worker.
    __sync_synchronize();
    if (!check("signal", sysSpuThreadWriteSignal(worker, 0, ticket))) {
        enabled = false;
        return false;
    }
    pending = true;
#ifdef BARONY_PS3_DEVTOOL
    timing.outstanding = true;
#endif
    return true;
}

bool done() { return pending && reply[0] == ticket; }
bool maskReady() { return pending && __atomic_load_n(&reply[4], __ATOMIC_ACQUIRE) == ticket; }

bool finish(unsigned timeoutUs)
{
    if (!pending) return false;
    pending = false;
    if (reply[0] != ticket) {
        if (!timeoutUs) {
#ifdef BARONY_PS3_DEVTOOL
            ++timing.missed;
#endif
            return false;
        }
        const auto begin = sysGetSystemTime();
        while (reply[0] != ticket) {
            const auto elapsed = sysGetSystemTime() - begin;
            if (elapsed >= timeoutUs) {
#ifdef BARONY_PS3_DEVTOOL
                timing.wait += elapsed;
                ++timing.missed;
#endif
                return false;
            }
        }
#ifdef BARONY_PS3_DEVTOOL
        timing.wait += sysGetSystemTime() - begin;
#endif
    }
    __sync_synchronize();
#ifdef BARONY_PS3_DEVTOOL
    recordDuration();
#endif
    ++completed;
    return true;
}
} // namespace barony::spu
