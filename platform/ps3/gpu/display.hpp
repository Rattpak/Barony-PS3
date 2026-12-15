#pragma once

#include <rsx/rsx.h>
#include <sysutil/video.h>
#include <sys/systime.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "fifo_arena.hpp"

namespace barony::gpu::detail {

// Shared by the diagnostic display probe and the game. Own one per process.
struct Display {
    gcmContextData *context = nullptr;
    gcmConfiguration memory{};
    gcmSurface surface{};
    volatile gcmControlRegister *control = nullptr;
    uint32_t *queueStart = nullptr;
    uint32_t queueOffset = 0, wraps = 0;
    volatile uint32_t *fence = nullptr;
    uint32_t color[3]{}, used = 0, pitch = 0;
    uint16_t w = 0, h = 0;
    const char *error = nullptr;
    static constexpr unsigned kMiB = 1u << 20;
    static constexpr unsigned kCommands = kMiB / 4;
    static constexpr uint8_t kFence = 72;

    int failure(const char *step, int code)
    {
        error = step;
        return code;
    }

    int initDevice(void *io, unsigned bytes=kMiB)
    {
        const int rc = rsxInit(&context, kCommands, bytes, io);
        if (rc == 0) {
            gcmGetConfiguration(&memory);
            fence = gcmGetLabelAddress(kFence);
        }
        return rc;
    }

    // Track payload bytes. rsxMemalign handles heap metadata and padding.
    void *reserveLocal(uint32_t bytes, uint32_t *offset)
    {
        void *p = rsxMemalign(256, bytes);
        if (!p) return nullptr;
        if (rsxAddressToOffset(p, offset) != 0) {
            rsxFree(p);
            return nullptr;
        }
        used += bytes;
        return p;
    }

    int configureDisplay()
    {
        // Keep GCM's initialization commands intact. The first application
        // command is the earliest safe jump destination, not IO offset zero.
        control = gcmGetControlRegister();
        if (!control || !context) return failure("fifo_control", -15);
        queueStart = context->current;
        const uintptr_t base = uintptr_t(memory.ioAddress);
        const uintptr_t start = uintptr_t(queueStart), end = uintptr_t(context->end);
        const int converted = gcmAddressToOffset(queueStart, &queueOffset);
        printf("rsx fifo io=%p size=%u begin=%p first=%p end=%p offset=%08x rc=%08x put=%08x get=%08x\n",
               memory.ioAddress, memory.ioSize, context->begin, queueStart, context->end,
               queueOffset, unsigned(converted), control->put, control->get);
        fflush(stdout);
        if (start < base || start >= end || end > base + kCommands ||
            ((start | end) & 3) || converted ||
            queueOffset != start - base || end - start <= 4608 * 4)
            return failure("fifo_range", -16);
        const int primary = VIDEO_PRIMARY;
        videoState state;
        int result = videoGetState(primary, 0, &state);
        if (result != 0) return failure("video_state", result);
        videoConfiguration config;
        memset(&config, 0, sizeof(config));
        config.resolution = state.displayMode.resolution;
        const int automatic = videoGetResolutionAvailability(primary, VIDEO_RESOLUTION_720,
                                                              VIDEO_ASPECT_AUTO, 0);
        const int wide = videoGetResolutionAvailability(primary, VIDEO_RESOLUTION_720,
                                                        VIDEO_ASPECT_16_9, 0);
        printf("rsx video current=%u available720_auto=%d available720_wide=%d\n",
               config.resolution, automatic, wide);
        if (automatic == 1 || wide == 1)
            config.resolution = VIDEO_RESOLUTION_720;
        videoResolution res;
        result = videoGetResolution(config.resolution, &res);
        if (result != 0) return failure("video_size", result);
        if (res.width < 640 || res.width > 1920 || res.height < 480 || res.height > 1080)
            return failure("unsupported_video_size", -2);
        w = res.width;
        h = res.height;
        config.format = VIDEO_BUFFER_FORMAT_XRGB;
        config.aspect = (wide == 1 && automatic != 1) ? VIDEO_ASPECT_16_9 : VIDEO_ASPECT_AUTO;
        config.pitch = (w * 4 + 63) & ~63;
        pitch = config.pitch;
        // Zero waits until output has stopped before we touch local memory.
        result = videoConfigure(primary, &config, NULL, 0);
        if (result != 0) return failure("video_configure", result);

        gcmSurface &s = surface;
        s.type = GCM_SURFACE_TYPE_LINEAR;
        s.antiAlias = GCM_SURFACE_CENTER_1;
        s.width = w;
        s.height = h;
        s.colorFormat = GCM_SURFACE_A8R8G8B8;
        s.colorTarget = GCM_SURFACE_TARGET_0;
        s.depthFormat = GCM_SURFACE_ZETA_Z24S8;
        s.depthLocation = GCM_LOCATION_RSX;
        s.depthPitch = config.pitch;
        for (unsigned i = 0; i < 4; ++i) {
            s.colorLocation[i] = GCM_LOCATION_RSX;
            s.colorPitch[i] = i == 0 ? config.pitch : 64;
        }
        const uint32_t bytes = h * config.pitch;
        if (!reserveLocal(bytes, &s.depthOffset)) return failure("depth_alloc", -3);
        for (unsigned i = 0; i < 2; ++i) {
            if (!reserveLocal(bytes, &color[i])) return failure("color_alloc", -4);
            result = gcmSetDisplayBuffer(i, color[i], config.pitch, w, h);
            if (result != 0) return failure("display_buffer", result);
        }
        gcmSetFlipMode(GCM_FLIP_VSYNC);
        for (unsigned i = 0; i < 8; ++i)
            rsxSetViewportClip(context, i, w, h);
        printf("rsx display=%ux%u pitch=%u xdr=%u commands=%u local=%u targets=%u\n",
               w, h, config.pitch, memory.ioSize, kCommands,
               memory.localSize, used);
        return 0;
    }

    bool waitGet(uint32_t offset) const
    {
        const uint64_t deadline = sysGetSystemTime() + 1500000;
        while (control->get != offset) {
            if (uint64_t(sysGetSystemTime()) >= deadline) {
                printf("rsx fifo timeout destination=%08x put=%08x get=%08x\n",
                       offset, control->put, control->get);
                return false;
            }
            sysUsleep(100);
        }
        __asm__ volatile("sync" ::: "memory");
        return true;
    }

    // A guarded rollover publishes the jump and lets the CPU fill only
    // the retired prefix until RSX has followed it. A small or unverified
    // FIFO still waits for both GET positions as before.
    bool reserveCommands(unsigned words, bool* guarded=nullptr)
    {
        if (context->current < queueStart || context->current >= context->end) return false;
        if (unsigned(context->end - context->current) > words) return true;
        if (unsigned(context->end - queueStart) <= words) return false;
        uint32_t tail = 0;
        if (gcmAddressToOffset(context->current, &tail) || tail <= queueOffset) return false;
        if (arena::active) {
            const auto base = arena::effective(uintptr_t(memory.ioAddress));
            if (context!=gGcmContext || context->begin!=queueStart || queueOffset!=arena::offset ||
                arena::effective(uintptr_t(context->current))!=base+tail || !arena::validArena(
                    uintptr_t(queueStart)-base, tail, arena::effective(uintptr_t(context->end))-base))
                return false;
        }
        ++wraps;
#ifdef BARONY_GPU_CHECK
        // The game already records these counters. Mixing buffered stdout
        // with the live timing stream can split a TTY payload mid-record.
        if (wraps < 4 || (wraps & (wraps - 1)) == 0)
            printf("rsx fifo wrap=%u tail=%08x jump=%08x put=%08x get=%08x\n",
                   wraps, tail, queueOffset, control->put, control->get);
#endif
        const bool overlap=guarded && arena::active && arena::canWrap(control->get,tail,words);
        if (!overlap) {
            rsxFlushBuffer(context);
            if (!waitGet(tail)) return false;
        }
        rsxSetJumpCommand(context, queueOffset);
        context->current = queueStart;
        rsxFlushBuffer(context);
        if (overlap) {
            *guarded=true;
            return true;
        }
        return waitGet(queueOffset);
    }

    void setTarget(unsigned back)
    {
        surface.colorOffset[0] = color[back];
        rsxSetSurface(context, &surface);
        rsxSetColorMask(context, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G |
                                GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    }

    bool addScanout()
    {
        const uint32_t bytes=h*pitch;
        void* extra=reserveLocal(bytes,&color[2]);
        if (!extra) return false;
        if (!gcmSetDisplayBuffer(2,color[2],pitch,w,h)) return true;
        rsxFree(extra);
        used-=bytes;
        return false;
    }

    int queueFlip(unsigned back, uint32_t serial, bool overlap=false)
    {
        // Order any final unflushed vertex appends before the display API
        // can publish its command stream. Ordinary PUTs use rsxFlushBuffer.
        __asm__ volatile("sync" ::: "memory");
        const int rc = gcmSetFlip(context, back);
        if (rc != 0) return rc;
        if (!overlap) gcmSetWaitFlip(context);
        submitFence(serial);
        return 0;
    }

    void submitFence(uint32_t serial)
    {
        rsxSetWriteBackendLabel(context, kFence, serial);
        rsxFlushBuffer(context);
    }

    bool wait(uint32_t serial) const
    {
        const uint64_t deadline = sysGetSystemTime() + 1500000;
        while (*fence != serial) {
            if (uint64_t(sysGetSystemTime()) >= deadline) return false;
            sysUsleep(250);
        }
        __asm__ volatile("sync" ::: "memory");
        return true;
    }
};

} // namespace barony::gpu::detail
