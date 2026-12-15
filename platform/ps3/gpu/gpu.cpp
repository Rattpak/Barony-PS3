#include "gpu.hpp"
#include "layout.hpp"
#include "commands.hpp"
#include "frame_reserve.hpp"
#include "tone.hpp"
#include "mesh.hpp"
#include "indexed.hpp"
#include "world_quads.hpp"
#include "overlay.hpp"
#if !defined(NDEBUG) || defined(BARONY_PS3_DEVTOOL)
#include "capture.hpp"
#endif
#ifndef NDEBUG
#include "eye.hpp"
#endif
#include "fifo_arena.hpp"
#include "flip.hpp"
#include "display.hpp"
#include "barony_programs.h"
#include <malloc.h>
#include <stdlib.h>

namespace barony::gpu {
namespace {
using detail::Display;
using detail::FlipState;
using MeshPath=mesh::detail::Path;

// The stream is append-only until a backend fence. Split long draws on
// triangle boundaries and wait before reusing even one byte of the stream.
constexpr unsigned streamSize = 49152;
static_assert(streamSize==mesh::detail::elements && 18+(streamSize+255)/256<=256);
static_assert(streamSize % 6 == 0 && (streamSize/2 * sizeof(Vertex)) % 256 == 0 &&
              (streamSize/2 * sizeof(Bias)) % 256 == 0);
constexpr unsigned slots = 16384;
constexpr unsigned clearMask = GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A;
constexpr uint8_t targetLabel = Display::kFence + 1;
static_assert(sizeof(Vertex) == 40 && offsetof(Vertex, u) == 16 && offsetof(Vertex, r) == 24);

struct Texture {
    gcmTexture info;
    void *memory;
    uint32_t handle, lastUse, depthOffset;
    uint16_t next, generation;
};

struct Fragment {
    const rsxFragmentProgram *program;
    uint32_t offset;
};

struct Device {
    Display display;
    detail::CommandState commands;
    const uint32_t *submitted;
    const uint32_t *writableEnd;
    bool started, ready, dirtyTextures, usingBias, touched;
    detail::Rotation buffers;
    int64_t flipStamp;
    unsigned cursor, frameWords;
#ifndef NDEBUG
    unsigned asyncWraps,wrapDrains;
    unsigned eyeWidth;
    detail::DeferredFrame deferred;
#endif
    uint32_t serial, vertexOffset, barrier;
    uint16_t freeHead, retiredHead, previousHead;
    Texture textures[slots + 1]; // zero is the null handle and list terminator
    Texture *target;
    Vertex *stream;
    uint8_t streamLocation=GCM_LOCATION_RSX;
    Bias *biases;
    uint32_t biasOffset;
    uint32_t quadOffset;
    bool quadTable;
    const rsxVertexProgram *vertex, *lit;
    void *vertexCode, *litCode;
    Fragment solid, modulate, compose;
    Fragment sceneSolid, sceneModulate, sceneCompose;
    gcmTexture tone;
    const rsxVertexProgram *meshProgram, *identityProgram, *directProgram, *modulateProgram;
    void *meshCode, *identityCode, *directCode, *modulateCode;
    mesh::Vertex *meshStream;
    mesh::detail::Cache meshCache;
    mesh::Stats meshStats;
    uint32_t meshOffset;
    uint32_t meshBase;
#ifndef NDEBUG
    uint64_t indexedVertices,flatVertices;
    uint64_t modelInputs,skippedInputs,extraSpans;
    uint64_t identityInputs,directInputs,modulateInputs;
    unsigned rejectedModels;
#endif
    bool usingMesh;
    MeshPath meshPath;
    bool fastMesh=BARONY_PS3_FAST_MESH;
    Stats counters;
};
Device device{};
Display &display = device.display;

volatile unsigned arenaOverflow = 0;

// Only our explicit, bounded GET checks may roll the buffer. An
// underestimated command group must never call the default ring callback.
s32 rejectRollover(gcmContextData*, u32 count)
{
    arenaOverflow = count ? count : 1;
    return -1;
}

// Positive results reject the trial before changing any active state.
// Once switching has started, do not submit more commands on a failure.
int startArena(void* allocation)
{
    namespace a = detail::arena;
    static_assert(Display::kMiB==a::alignment && Display::kCommands==a::defaults);
    const auto base = a::effective(uintptr_t(display.memory.ioAddress));
    if (!a::validMemory(uintptr_t(allocation), base, display.memory.ioSize,
                        a::effective(uintptr_t(display.memory.localAddress)), display.memory.localSize))
        return 1;
    auto *old = display.context;
    const auto first = a::effective(uintptr_t(old->begin))-base;
    const auto limit = a::effective(uintptr_t(old->end))-base;
    auto *cursor = old->current;
    const auto tail = uintptr_t(cursor)-base;
    if (old!=gGcmContext || cursor!=rsxGetCurrentBuffer() ||
        !a::validOriginal(first, uintptr_t(display.queueStart)-base, tail, limit) ||
        !a::separate(base, uintptr_t(old), sizeof(*old)) ||
        !a::separate(base, uintptr_t(display.control), sizeof(*display.control)) ||
        !a::separate(base, uintptr_t(display.fence), sizeof(*display.fence)) ||
        !a::separate(base, uintptr_t(gcmGetLabelAddress(targetLabel)), sizeof(uint32_t))) return 2;
    const auto mapped = [base](unsigned expected) {
        uint32_t actual = 0;
        return !gcmAddressToOffset(reinterpret_cast<void*>(base+expected), &actual) &&
               actual==expected;
    };
    if (display.queueOffset!=uintptr_t(display.queueStart)-base ||
        !mapped(first) || !mapped(display.queueOffset) || !mapped(tail) || !mapped(limit) ||
        !a::checkOffsets(mapped)) return 3;

    auto *start = reinterpret_cast<u32*>(base+a::offset);
    // Pinned PSL1GHT accepts words in rsxSetupContextData and reserves
    // four words at the end. Verify this and the packed callback before use.
    gcmContextData preview{};
    rsxSetupContextData(&preview, start, a::words, rejectRollover);
    if (preview.begin!=start || preview.current!=start ||
        a::effective(uintptr_t(preview.end))!=base+a::end ||
        !preview.callback || uintptr_t(preview.callback)!=uintptr_t(rejectRollover)+16) return 4;
    opd32 handler{};
    memcpy(&handler, reinterpret_cast<const void*>(uintptr_t(preview.callback)), sizeof(handler));
    if (!handler.func || !handler.rtoc) return 5;

    rsxFlushBuffer(old);
    if (display.control->put!=tail || !display.waitGet(tail)) return -1;
    // rsxSetCurrentBuffer selects librsx's user context and accepts bytes.
    // Install the checked bounds and callback on that same live context.
    gcmContextData *next = nullptr;
    rsxSetCurrentBuffer(&next, start, a::bytes);
    if (!next || next==old || next!=gGcmContext || next->begin!=start ||
        next->current!=start || a::effective(uintptr_t(next->end))!=base+a::offset+a::bytes-4 ||
        !a::separate(base, uintptr_t(next), sizeof(*next))) return -2;
    rsxSetupContextData(next, start, a::words, rejectRollover);
    if (next->begin!=start || next->current!=start || next->end!=preview.end ||
        next->callback!=preview.callback || rsxGetCurrentBuffer()!=start) return -3;
    rsxSetJumpCommand(old, a::offset);
    if (old->current!=cursor+1 || *cursor!=(0x20000000u|a::offset)) return -4;
    rsxFlushBuffer(next);
    if (display.control->put!=a::offset || !display.waitGet(a::offset)) return -5;
    display.context = next;
    display.queueStart = start;
    display.queueOffset = a::offset;
    device.frameWords = a::frame;
    a::active = true;
    return 0;
}

bool fail(const char *stage, int code = 0, bool terminal = false)
{
    const unsigned n = ++device.counters.failures;
    if (terminal || n == 1 || (n & (n - 1)) == 0)
        printf("barony gpu failure=%s code=%08x count=%u local=%u\n",
               stage, unsigned(code), n, display.used);
    if (terminal) device.ready = false;
    return false;
}

bool reserveNow(unsigned words)
{
    if (arenaOverflow) return fail("fifo_callback", arenaOverflow, true);
    const auto* cursor=display.context->current;
    if (cursor>=display.queueStart && cursor<device.writableEnd &&
        unsigned(device.writableEnd-cursor)>words) return true;
    const uint64_t begin = sysGetSystemTime();
    if (device.writableEnd!=display.context->end) {
        // GET was in the last quarter when we issued the jump. Seeing
        // it in the prefix now proves that it has crossed the old tail.
        if (cursor<display.queueStart || cursor>=device.writableEnd)
            return fail("fifo_guard",words,true);
        const unsigned tail=display.queueOffset+4*unsigned(cursor-display.queueStart);
        if (!detail::arena::consumedJump(display.control->get,tail)) {
            rsxFlushBuffer(display.context);
            if (!display.waitGet(tail)) return fail("fifo_guard_timeout",words,true);
            ++device.counters.waits;
            device.counters.waitUs+=sysGetSystemTime()-begin;
#ifndef NDEBUG
            ++device.wrapDrains;
#endif
        }
        __asm__ volatile("sync" ::: "memory");
        device.writableEnd=display.context->end;
        if (unsigned(device.writableEnd-cursor)>words) return true;
    }
    bool guarded=false;
    if (!display.reserveCommands(words,device.buffers.triple ? &guarded : nullptr))
        return fail("fifo_rewind", words, true);
    if (guarded) {
        device.writableEnd=display.queueStart+detail::arena::prefixWords;
#ifndef NDEBUG
        ++device.asyncWraps;
#endif
    }
    device.submitted = display.queueStart;
    ++detail::queueStats.wraps;
    detail::queueStats.waitUs += sysGetSystemTime() - begin;
    return true;
}

bool finishFlip();

bool reserve(unsigned words)
{
    // Every draw, target change and stream write reserves before issuing
    // commands. New allocations can still use unoccupied memory in parallel.
    if (detail::flipState.pending && !detail::flipState.stream && !finishFlip()) return false;
    return reserveNow(words);
}

void submitCommands(bool force=false)
{
    const auto *end = display.context->current;
    if (!force && device.submitted && end-device.submitted < 512) return;
    rsxFlushBuffer(display.context);
    device.submitted = end;
    ++detail::queueStats.kicks;
}

bool loadFragment(Fragment &out, const unsigned char *bytes)
{
    out.program = reinterpret_cast<const rsxFragmentProgram *>(bytes);
    void *code = nullptr;
    uint32_t size = 0;
    rsxFragmentProgramGetUCode(out.program, &code, &size);
    if (!code || !size) return false;
    void *dst = display.reserveLocal(size, &out.offset);
    if (!dst) return false;
    memcpy(dst, code, size);
    return true;
}

Texture *lookup(uint32_t handle)
{
    const unsigned index = handle & 0xffffu;
    if (!index || index > slots || device.textures[index].handle != handle) return nullptr;
    return &device.textures[index];
}

void reclaim(uint16_t index)
{
    Texture &t = device.textures[index];
    rsxFree(t.memory);
    t.memory = nullptr;
    const uint32_t bytes = detail::storage(t.info.width, t.info.height, t.depthOffset != 0).bytes;
    display.used -= bytes;
    device.counters.textureBytes -= bytes;
    // Never recycle a previously issued handle, even after generation wrap.
    if (t.generation != UINT16_MAX) {
        t.next = device.freeHead;
        device.freeHead = index;
    }
}

void reclaimList(uint16_t& head)
{
    while (head) {
        const uint16_t index = head;
        head = device.textures[index].next;
        reclaim(index);
    }
}

void retire(uint64_t elapsed)
{
    device.submitted = display.context->current;
    ++device.counters.waits;
    device.counters.waitUs += elapsed;
    device.cursor = 0;
    reclaimList(device.retiredHead);
}

bool synchronize(bool flip)
{
    // A read, update, mesh wrap or shutdown before any new command only
    // needs the existing fence. Never overwrite it with a second serial.
    if (detail::flipState.pending) {
#ifndef NDEBUG
        if (detail::flipState.stream) ++detail::flipState.atFence;
#endif
        if (!finishFlip()) return false;
        if (!detail::flipState.stream && !flip) return true;
    }
    if (!reserve(256)) return false;
    const uint64_t begin = sysGetSystemTime();
    device.serial = FlipState::next(device.serial);
    if (flip) {
        const int rc = display.queueFlip(device.buffers.back, device.serial);
        if (rc) return fail("flip", rc, true);
    } else {
        display.submitFence(device.serial);
    }
    if (!display.wait(device.serial)) return fail("fence_timeout", device.serial, true);
    retire(sysGetSystemTime() - begin);
    return true;
}

void bindMeshBase(uint32_t offset)
{
    auto *ctx = display.context;
    rsxBindVertexArrayAttrib(ctx, 0, 0, offset, sizeof(mesh::Vertex),
                            4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 3, 0, offset + offsetof(mesh::Vertex,r),
                            sizeof(mesh::Vertex), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    device.meshBase=offset;
}

void bindStreamBase(uint32_t offset)
{
    auto *ctx = display.context;
    rsxBindVertexArrayAttrib(ctx, 0, 0, offset, sizeof(Vertex),
                            4, GCM_VERTEX_DATA_TYPE_F32, device.streamLocation);
    rsxBindVertexArrayAttrib(ctx, 8, 0, offset + offsetof(Vertex, u),
                            sizeof(Vertex), 2, GCM_VERTEX_DATA_TYPE_F32, device.streamLocation);
    rsxBindVertexArrayAttrib(ctx, 3, 0, offset + offsetof(Vertex, r),
                            sizeof(Vertex), 4, GCM_VERTEX_DATA_TYPE_F32, device.streamLocation);
}

void selectProgram(bool bias, bool model=false, MeshPath path=MeshPath::Standard)
{
    auto *ctx = display.context;
    if (model) {
        if (path==MeshPath::Modulate) rsxLoadVertexProgram(ctx,device.modulateProgram,device.modulateCode);
        else if (path==MeshPath::Direct) rsxLoadVertexProgram(ctx,device.directProgram,device.directCode);
        else if (path==MeshPath::Identity) rsxLoadVertexProgram(ctx,device.identityProgram,device.identityCode);
        else rsxLoadVertexProgram(ctx,device.meshProgram,device.meshCode);
        device.meshPath=path;
        if (device.usingMesh) return; // all mesh programs read the same attributes
        bindMeshBase(device.meshOffset);
        rsxBindVertexArrayAttrib(ctx, 8, 0, 0, 0, 0, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxBindVertexArrayAttrib(ctx, 9, 0, 0, 0, 0, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        device.usingMesh = true;
        return;
    }
    device.usingMesh = false;
    rsxLoadVertexProgram(ctx, bias ? device.lit : device.vertex, bias ? device.litCode : device.vertexCode);
    bindStreamBase(device.vertexOffset);
    rsxBindVertexArrayAttrib(ctx, 9, 0, device.biasOffset, sizeof(Bias), bias ? 4 : 0,
                            GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    device.usingBias = bias;
}

bool reserveState(unsigned words, const State &state, bool scene)
{
#ifndef NDEBUG
    if (scene) {
        const unsigned width = detail::eyeWidth(device.eyeWidth, state.nearDepth, state.farDepth);
        if (width != device.tone.width) {
            // librsx emits nine words. Offset, one-row pitch, normalized
            // coordinates, sampler filtering and texel storage are unchanged.
            if (!reserve(words + 9)) return false;
            device.tone.width = width;
            rsxLoadTexture(display.context, 1, &device.tone);
            return true;
        }
    }
#else
    (void)state;
    (void)scene;
#endif
    return reserve(words);
}

void bindState(const State &state, const detail::Layout &layout, const Texture *texture, bool bias,
               bool scene, bool model=false, MeshPath path=MeshPath::Standard)
{
    auto *ctx = display.context;
    if (device.usingMesh != model || (model ? device.meshPath != path : device.usingBias != bias))
        selectProgram(bias,model,path);
    const Rect &v = layout.bounds, &s = layout.clip;
    using Changes=detail::CommandState;
    const unsigned mask=device.commands.changes(state,s,bias,scene,model,device.dirtyTextures);
    if (mask & Changes::Viewport)
        rsxSetViewport(ctx, v.x, v.y, v.w, v.h, state.nearDepth, state.farDepth,
                       layout.scale, layout.offset);
    if (mask & Changes::Scissor) rsxSetScissor(ctx, s.x, s.y, s.w, s.h);
    if (mask & Changes::Depth) {
        rsxSetDepthTestEnable(ctx, state.depthTest);
        rsxSetDepthWriteEnable(ctx, state.depthTest && state.depthWrite);
    }
    if (mask & Changes::Cull) {
        rsxSetCullFaceEnable(ctx, state.cullBack);
        rsxSetFrontFace(ctx, state.frontCW ? GCM_FRONTFACE_CW : GCM_FRONTFACE_CCW);
    }
    if (mask & Changes::Blend) rsxSetBlendEnable(ctx, state.blend);
    if ((mask & Changes::Blend) && state.blend) {
        const auto mode = state.alphaBlend;
        rsxSetBlendFunc(ctx, GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA,
                        mode == AlphaBlend::SourceOver ? GCM_ONE : GCM_SRC_ALPHA,
                        mode == AlphaBlend::Additive ? GCM_ONE : GCM_ONE_MINUS_SRC_ALPHA);
    }
    if (mask & Changes::Alpha) rsxSetAlphaTestEnable(ctx, state.alphaTest);
    const Fragment &fp = scene
        ? (bias ? device.sceneCompose : texture ? device.sceneModulate : device.sceneSolid)
        : (bias ? device.compose : texture ? device.modulate : device.solid);
    if (mask & Changes::Shader)
        rsxLoadFragmentProgramLocation(ctx, fp.program, fp.offset, GCM_LOCATION_RSX);
    if ((scene || texture) && device.dirtyTextures) {
        __asm__ volatile("sync" ::: "memory");
        rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
        device.dirtyTextures = false;
    }
    if (!(mask & Changes::Sampler)) return;
    if (texture) {
        rsxLoadTexture(ctx, 0, &texture->info);
#ifndef NDEBUG
        if (detail::samplerState.enabled) ++detail::samplerState.descriptors;
#endif
        // The nine-word descriptor doesn't write the separate wrap,
        // enable or filter registers. Preserve every texture reload.
        if (mask & Changes::KeepControls) {
#ifndef NDEBUG
            ++detail::samplerState.kept;
#endif
            return;
        }
        const unsigned filter = state.linear ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST;
        const unsigned wrap = state.repeat ? GCM_TEXTURE_REPEAT : GCM_TEXTURE_CLAMP_TO_EDGE;
        rsxTextureFilter(ctx, 0, 0, filter, filter, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
        rsxTextureWrapMode(ctx, 0, wrap, wrap, wrap, GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
                           GCM_TEXTURE_ZFUNC_NEVER, 0);
    }
    rsxTextureControl(ctx, 0, texture != nullptr, 0, 0, GCM_TEXTURE_MAX_ANISO_1);
}

bool beginFrame()
{
    // With two surfaces WaitFlip protects scanout. With three the free
    // surface is distinct from both the front and pending surfaces.
    // Reserve early to move a potential FIFO rewind ahead of scene submission.
    if (!reserveNow(device.frameWords)) return false;
    device.commands.reset();
    display.setTarget(device.buffers.back);
    device.touched = false;
    auto *ctx = display.context;
    __asm__ volatile("sync" ::: "memory");
    for (unsigned i = 0; i < 8; ++i)
        rsxSetViewportClip(ctx, i, display.w, display.h);
    selectProgram(false);
    rsxSetDepthFunc(ctx, GCM_LESS);
    rsxSetCullFace(ctx, GCM_CULL_BACK);
    rsxSetAlphaFunc(ctx, GCM_GREATER, 0);
    rsxSetBlendEquation(ctx, GCM_FUNC_ADD, GCM_FUNC_ADD);
#ifndef NDEBUG
    device.tone.width = detail::toneEntries;
#endif
    rsxLoadTexture(ctx, 1, &device.tone);
    rsxTextureFilter(ctx, 1, 0, GCM_TEXTURE_NEAREST, GCM_TEXTURE_NEAREST, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    rsxTextureWrapMode(ctx, 1, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE,
                       GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
                       GCM_TEXTURE_ZFUNC_NEVER, 0);
    rsxTextureControl(ctx, 1, true, 0, 0, GCM_TEXTURE_MAX_ANISO_1);
    device.dirtyTextures = true;
    return true;
}

bool finishFlip()
{
    auto& flip = detail::flipState;
    const uint64_t start = sysGetSystemTime();
    const uint32_t serial = flip.stream ? device.serial : FlipState::next(device.serial);
    if (!display.wait(serial)) return fail("flip_timeout", serial, true);
    // A backend label protects the previous stream lane and textures.
    // In triple-buffer mode also confirm scanout before reusing a surface
    // or requesting another flip. A timestamp change is unambiguous with
    // one outstanding flip. The new frame can already be rendering here.
#ifndef NDEBUG
    const uint64_t backend=sysGetSystemTime();
#endif
    if (device.buffers.triple) {
        for (;;) {
            const auto stamp=gcmGetLastFlipTime();
            if (stamp>device.flipStamp && stamp>0) {
                device.flipStamp=stamp;
                break;
            }
            if (uint64_t(sysGetSystemTime())-start>=1500000)
                return fail("scanout_timeout",serial,true);
            sysUsleep(100);
        }
    }
    const uint64_t end = sysGetSystemTime();
#ifndef NDEBUG
    flip.backendUs+=backend-start;
    flip.scanoutUs+=end-backend;
    flip.complete(start, end, device.buffers.triple ? device.flipStamp : gcmGetLastFlipTime(),
                  gcmGetVBlankCount());
#else
    flip.pending = false;
#endif
    if (flip.stream) {
        // Preserve current commands, texture retirement and stream cursor.
        ++device.counters.waits;
        device.counters.waitUs += end-start;
        reclaimList(device.previousHead);
        return true;
    }
    device.serial = serial;
    retire(end - start);
    return beginFrame();
}

} // namespace

#ifndef NDEBUG
void detail::setEyeWidth(unsigned width)
{
    device.eyeWidth = width;
}
#endif

bool init()
{
    if (device.started) return device.ready;
    device.started = true;
    void *io = memalign(detail::arena::alignment, detail::arena::mapping);
    if (!io) return fail("io_alloc");
    const int initResult = display.initDevice(io, detail::arena::mapping);
    if (initResult) {
        free(io);
        return fail("gcm_init", initResult);
    }
    if (!display.fence || !display.context || !display.memory.localAddress)
        return fail("gcm_config");
    *display.fence = 0;
    volatile uint32_t *barrier = gcmGetLabelAddress(targetLabel);
    if (!barrier) return fail("target_label");
    *barrier = 0;
    const int rc = display.configureDisplay();
    if (rc) return fail(display.error, rc);
    device.frameWords = detail::normalFrameWords;
    bool useArena = true, useStream = true;
#ifndef NDEBUG
    device.eyeWidth = detail::toneEntries;
    // Default to production behavior. Explicit '0' or malformed opt-outs
    // restore each older implementation independently.
    const auto enabled = [](const char* path, bool fallback=true) {
        auto* f = std::fopen(path, "rb");
        if (!f) return fallback;
        const bool requested = debug::requested(f);
        return std::fclose(f)==0 && requested;
    };
    detail::flipState.enabled = enabled("/app_home/flip-overlap.txt");
    useStream = enabled("/app_home/flip-stream.txt");
    detail::samplerState.enabled = enabled("/app_home/sampler-state.txt");
    useArena = enabled("/app_home/fifo-arena.txt");
    mesh::detail::useIndices = enabled("/app_home/indexed-models.txt",mesh::detail::indexedDefault);
    device.fastMesh = enabled("/app_home/fast-mesh.txt",device.fastMesh);
    std::printf("BNY_INDEX active=%u\n",unsigned(mesh::detail::useIndices));
    std::printf("BNY_FLIP overlap=%u\n", unsigned(detail::flipState.enabled));
    const unsigned capacity = unsigned(display.context->end - display.queueStart);
    auto* marker = std::fopen("/app_home/fifo-4096.txt", "rb");
    device.frameWords = detail::frameWords(marker, capacity);
    if (marker && std::fclose(marker) != 0) device.frameWords = detail::normalFrameWords;
#endif
    // The smaller original FIFO remains usable on unsupported mappings.
    // A failed handoff after the first submitted command is terminal.
    const int result = useArena && device.frameWords==detail::normalFrameWords ? startArena(io) : 6;
    if (result<0) return fail("fifo_switch", result, true);
    device.writableEnd=display.context->end;
    constexpr unsigned base=detail::arena::vertices;
    static_assert(!base || (base%256==0 &&
        base+sizeof(Vertex)*streamSize+65536<=detail::arena::scratch));
    if (base && detail::arena::active) {
        device.stream=reinterpret_cast<Vertex*>(static_cast<unsigned char*>(io)+base);
        device.vertexOffset=base;
        device.streamLocation=GCM_LOCATION_CELL;
    } else {
        device.stream = static_cast<Vertex *>(
            display.reserveLocal(streamSize * sizeof(Vertex), &device.vertexOffset));
    }
    if (!device.stream) return fail("stream_alloc");
    device.biases = static_cast<Bias *>(display.reserveLocal(streamSize * sizeof(Bias), &device.biasOffset));
    if (!device.biases) return fail("bias_alloc");
    detail::flipState.configure(useStream, detail::arena::active);
    bool triple=detail::flipState.stream;
#ifndef NDEBUG
    triple=triple && enabled("/app_home/flip-triple.txt");
#endif
    device.buffers.triple=triple && display.addScanout();
#ifndef NDEBUG
    std::printf("BNY_SCAN buffers=%u stream_xdr=%u\n",device.buffers.triple ? 3u : 2u,
                unsigned(device.streamLocation==GCM_LOCATION_CELL));
#endif
    if (detail::flipState.stream) device.frameWords = detail::normalFrameWords;
#ifndef NDEBUG
    std::printf("BNY_STREAM active=%u capacity=%u\n", unsigned(detail::flipState.stream),
                detail::flipState.capacity(streamSize));
    std::printf("BNY_ARENA active=%u result=%d offset=%08x put=%08x get=%08x\n",
        unsigned(detail::arena::active), result, display.queueOffset,
        display.control->put, display.control->get);
    std::printf("BNY_FIFO reserve=%u capacity=%u\n", device.frameWords,
        unsigned(display.context->end - display.queueStart));
    std::printf("BNY_SAMPLER trial=%u\n", unsigned(detail::samplerState.enabled));
    std::fflush(stdout);
#endif
    device.vertex = reinterpret_cast<const rsxVertexProgram *>(clipProgram);
    uint32_t bytes = 0;
    rsxVertexProgramGetUCode(device.vertex, &device.vertexCode, &bytes);
    if (!device.vertexCode || !bytes) return fail("clip_program");
    device.meshProgram = reinterpret_cast<const rsxVertexProgram *>(meshProgram);
    rsxVertexProgramGetUCode(device.meshProgram, &device.meshCode, &bytes);
    if (!device.meshCode || !bytes) return fail("mesh_program");
    device.identityProgram = reinterpret_cast<const rsxVertexProgram *>(mesh_identityProgram);
    rsxVertexProgramGetUCode(device.identityProgram, &device.identityCode, &bytes);
    if (!device.identityCode || !bytes) return fail("mesh_identity_program");
    device.directProgram = reinterpret_cast<const rsxVertexProgram *>(mesh_directProgram);
    rsxVertexProgramGetUCode(device.directProgram, &device.directCode, &bytes);
    if (!device.directCode || !bytes) return fail("mesh_direct_program");
    device.modulateProgram = reinterpret_cast<const rsxVertexProgram *>(mesh_modulateProgram);
    rsxVertexProgramGetUCode(device.modulateProgram, &device.modulateCode, &bytes);
    if (!device.modulateCode || !bytes) return fail("mesh_modulate_program");
    device.lit = reinterpret_cast<const rsxVertexProgram *>(litProgram);
    rsxVertexProgramGetUCode(device.lit, &device.litCode, &bytes);
    if (!device.litCode || !bytes || !loadFragment(device.solid, solidProgram) ||
        !loadFragment(device.modulate, modulateProgram) ||
        !loadFragment(device.compose, composeProgram) ||
        !loadFragment(device.sceneSolid, scene_solidProgram) ||
        !loadFragment(device.sceneModulate, scene_modulateProgram) ||
        !loadFragment(device.sceneCompose, scene_composeProgram)) return fail("program_load");
    auto &tone = device.tone;
    tone.format = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN | GCM_TEXTURE_FORMAT_NRM;
    tone.width = detail::toneEntries;
    tone.height = 1;
    tone.dimension = GCM_TEXTURE_DIMS_2D;
    tone.mipmap = tone.depth = 1;
    tone.location = GCM_LOCATION_RSX;
    tone.pitch = tone.width * 4;
    tone.remap = 0xaae4;
    auto *lut = static_cast<uint32_t *>(display.reserveLocal(tone.pitch, &tone.offset));
    if (!lut) return fail("scene_lut");
    for (unsigned i=0; i<tone.width; ++i) lut[i]=detail::toneEntry(i);
    if (void *table=display.reserveLocal(detail::quads::bytes,&device.quadOffset)) {
        if (device.quadOffset%128==0) {
            detail::quads::write(table);
            device.quadTable=true;
        } else {
            rsxFree(table);
            display.used-=detail::quads::bytes;
        }
    }
    for (unsigned i = 1; i < slots; ++i) device.textures[i].next = i + 1;
    device.freeHead = 1;
    if (!beginFrame()) return false;
    device.ready = true;
    return clear({}, 0xff000000, true, true);
}

int width() { return display.w; }
int height() { return display.h; }
int targetWidth() { return device.target ? device.target->info.width : width(); }
int targetHeight() { return device.target ? device.target->info.height : height(); }

Stats stats()
{
    Stats result = device.counters;
    result.waits += detail::queueStats.wraps;
    result.waitUs += detail::queueStats.waitUs;
    result.localBytes = display.used;
    result.localCapacity = display.memory.localSize;
    return result;
}

static void writeTexture(Texture &t, Rect area, const uint8_t *rgba, size_t pitch)
{
    for (int y = 0; y < area.h; ++y) {
        uint32_t *dst = static_cast<uint32_t *>(t.memory) + (area.y+y)*(t.info.pitch/4) + area.x;
        const uint8_t *src = rgba + size_t(y)*pitch;
        for (int x = 0; x < area.w; ++x) dst[x] = detail::pack(src + 4*x);
    }
}

static uint32_t allocate(int w, int h, const uint8_t *rgba, size_t pitch, bool target)
{
    if (!device.ready) return 0;
    if (!rgba) pitch = w > 0 ? size_t(w)*4 : 0;
    if (!detail::validRows(w, h, pitch) || (target && (w > 4095 || h > 4095))) {
        fail("texture_size");
        return 0;
    }
    const auto layout = detail::storage(w, h, target);
    const uint32_t row = layout.pitch, bytes = layout.bytes;
    uint32_t offset = 0;
    void *storage = device.freeHead ? display.reserveLocal(bytes, &offset) : nullptr;
    if (!storage && device.previousHead && detail::flipState.pending) {
#ifndef NDEBUG
        ++detail::flipState.atAllocation;
#endif
        if (!finishFlip()) return 0;
        if (device.freeHead) storage = display.reserveLocal(bytes, &offset);
    }
    if (!storage && device.retiredHead) {
        if (!synchronize(false)) return 0;
        if (device.freeHead) storage = display.reserveLocal(bytes, &offset);
    }
    if (!storage) {
        fail(device.freeHead ? "texture_alloc" : "texture_slots", bytes);
        return 0;
    }
    const uint16_t index = device.freeHead;
    Texture &t = device.textures[index];
    device.freeHead = t.next;
    t.handle = uint32_t(++t.generation) << 16 | index;
    t.memory = storage;
    t.lastUse = 0;
    t.depthOffset = target ? offset + layout.depthStart : 0;
    t.info.format = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN | GCM_TEXTURE_FORMAT_NRM;
    t.info.width = w;
    t.info.height = h;
    t.info.dimension = GCM_TEXTURE_DIMS_2D;
    t.info.mipmap = t.info.depth = 1;
    t.info.location = GCM_LOCATION_RSX;
    t.info.pitch = row;
    t.info.offset = offset;
    t.info.remap = 0xaae4; // identity ARGB
    if (rgba) {
        writeTexture(t, {0,0,w,h}, rgba, pitch);
    } else if (target) {
        memset(storage, 0, layout.depthStart);
        memset(static_cast<uint8_t *>(storage) + layout.depthStart, 255, row * h);
    } else {
        memset(storage, 0, bytes);
    }
    device.dirtyTextures = true;
    Stats &c = device.counters;
    ++c.uploads;
    c.textureBytes += bytes;
    if (c.textureBytes > c.peakTextureBytes) c.peakTextureBytes = c.textureBytes;
    return t.handle;
}

uint32_t upload(int w, int h, const uint8_t *rgba, size_t pitch)
{
    return allocate(w, h, rgba, pitch, false);
}

bool update(uint32_t texture, Rect area, const uint8_t *rgba, size_t pitch)
{
    if (!device.ready) return false;
    Texture *t = lookup(texture);
    if (!t || t->depthOffset || !rgba || !detail::validRows(area.w, area.h, pitch) ||
        area.x < 0 || area.y < 0 || area.x > int(t->info.width) - area.w ||
        area.y > int(t->info.height) - area.h) return fail("update_range", texture);
    if (detail::flipState.previous(t->lastUse,device.serial)) {
#ifndef NDEBUG
        ++detail::flipState.atUpdate;
#endif
        if (!finishFlip()) return false;
    }
    if (t->lastUse == FlipState::next(device.serial) && !synchronize(false)) return false;
    writeTexture(*t, area, rgba, pitch);
    device.dirtyTextures = true;
    ++device.counters.uploads;
    return true;
}

uint32_t createTarget(int w, int h)
{
    return allocate(w, h, nullptr, 0, true);
}

bool bindTarget(uint32_t handle)
{
    if (!device.ready) return false;
    Texture *target = lookup(handle);
    if (handle && (!target || !target->depthOffset)) return fail("target_handle", handle);
    if (device.target == target) return true;
    if (!reserve(128)) return false;
    device.commands.reset();
    auto *ctx = display.context;
    // A pass may consume the previous target, or overwrite a previously
    // sampled texture. Order both directions on RSX without a CPU round trip.
    const uint32_t pending = FlipState::next(device.serial);
    if ((device.target && device.target->lastUse == pending) ||
        (target && target->lastUse == pending)) {
        rsxSetWriteBackendLabel(ctx, targetLabel, ++device.barrier);
        rsxSetWaitLabel(ctx, targetLabel, device.barrier);
    }
    if (device.target) device.dirtyTextures = true;
    device.target = target;
    if (target) {
        gcmSurface surface = display.surface;
        surface.width = target->info.width;
        surface.height = target->info.height;
        surface.colorOffset[0] = target->info.offset;
        surface.depthOffset = target->depthOffset;
        surface.depthPitch = surface.colorPitch[0] = target->info.pitch;
        rsxSetSurface(ctx, &surface);
        target->lastUse = pending;
    } else {
        display.setTarget(device.buffers.back);
    }
    for (unsigned i = 0; i < 8; ++i)
        rsxSetViewportClip(ctx, i, targetWidth(), targetHeight());
    return true;
}

void release(uint32_t handle)
{
    if (!device.ready || !handle) return;
    Texture *t = lookup(handle);
    if (!t) { fail("release_stale", handle); return; }
    if (t == device.target && !bindTarget(0)) return;
    t->handle = 0;
    const uint16_t index = uint16_t(handle);
    if (t->lastUse == FlipState::next(device.serial)) {
        t->next = device.retiredHead;
        device.retiredHead = index;
    } else if (detail::flipState.previous(t->lastUse,device.serial)) {
        t->next = device.previousHead;
        device.previousHead = index;
    } else reclaim(index);
}

bool clear(const State &state, uint32_t argb, bool color, bool depth)
{
    if (!device.ready) return false;
    const Rect clip = detail::layout(state, {0,0,targetWidth(),targetHeight()}, true).clip;
    const unsigned mask = (color ? clearMask : 0) | (depth && state.depthWrite ? GCM_CLEAR_Z : 0);
    if (!clip.w || !mask) return true;
    if (!reserve(16)) return false;
    auto *ctx = display.context;
    rsxSetScissor(ctx, clip.x, clip.y, clip.w, clip.h);
    rsxSetDepthWriteEnable(ctx, state.depthWrite);
    rsxSetClearColor(ctx, argb);
    rsxSetClearDepthStencil(ctx, 0xffffff00);
    device.touched = true;
    rsxClearSurface(ctx, mask);
    device.commands.reset();
    if (!state.scissorEnabled && color && depth) submitCommands(true);
    if (device.target) device.target->lastUse = FlipState::next(device.serial);
    return true;
}

bool draw(const State &state, const Vertex *vertices, size_t count)
{
    return draw(state, vertices, count, nullptr);
}

template<bool quads=false>
static bool drawBatch(const State &state, const Vertex *vertices, size_t count, const Bias *bias, bool scene)
{
    if (!device.ready) return false;
    if (!count) return true;
    if (!vertices || count % (quads ? 4 : 3) || count > SIZE_MAX / sizeof(Vertex)) return fail("draw_range");
    if (!(state.nearDepth >= 0 && state.farDepth >= state.nearDepth && state.farDepth <= 1))
        return fail("depth_range");
    const detail::Layout layout = detail::layout(state, {0,0,targetWidth(),targetHeight()}, false);
    if (!layout.clip.w) return true;
    Texture *texture = lookup(state.texture);
    if (bias && !texture) return fail("bias_texture");
    if (state.texture && !texture) return fail("draw_stale", state.texture);
    if (texture && texture == device.target) return fail("target_feedback", state.texture);
    if (!reserveState(256, state, scene)) return false;
    bindState(state, layout, texture, bias != nullptr, scene);
    const unsigned capacity = detail::flipState.capacity(streamSize);
    const unsigned lane = detail::flipState.first(streamSize,device.buffers.lane);
    while (count) {
        if (capacity-device.cursor < (quads ? 4u : 3u) && !synchronize(false)) return false;
        // Flat draws use up to 192 batch words. Indexed draws use at most
        // two, plus the three stream attribute bindings and their restore.
        if (!reserve(256)) return false;
        const unsigned available = capacity - device.cursor;
        const unsigned first = lane + device.cursor;
        const auto span=quads ? detail::quads::span(count,available) : detail::quads::Span{};
        const unsigned chunk = quads ? span.vertices : count < available ? unsigned(count) : available;
        memcpy(device.stream + first, vertices, chunk * sizeof(Vertex));
        if (bias) {
            memcpy(device.biases + first, bias, chunk * sizeof(Bias));
            bias += chunk;
        }
        // Only the new append-only range was written. The commands below
        // cannot be fetched until PUT advances. librsx rsxFlushBuffer
        // executes hwsync before publishing PUT, including at jumps and
        // fences. Do not serialize the PPU once per sprite or UI quad.
        __asm__ volatile("" ::: "memory");
        // A previous draw can fetch the cache line containing the start of
        // this range before the PPU appends it. Six 40-byte vertices leave
        // the next quad 16 bytes short of a 256-byte boundary. Invalidate
        // source data on every append, including after a partial submission.
        // librsx's draw helper only clears transformed vertices.
        rsxInvalidateVertexCache(display.context);
        device.touched = true;
        if constexpr (quads) {
            // Keep the index offset aligned. Only these three attributes
            // are enabled by the unbiased clip program. Restore the base
            // immediately so subsequent cached binds see ordinary state.
            bindStreamBase(device.vertexOffset+first*sizeof(Vertex));
            rsxDrawIndexArray(display.context,GCM_TYPE_TRIANGLES,device.quadOffset,
                              span.indices,GCM_INDEX_TYPE_16B,GCM_LOCATION_RSX);
            bindStreamBase(device.vertexOffset);
        } else {
            rsxDrawVertexArray(display.context, GCM_TYPE_TRIANGLES, first, chunk);
        }
        // The full-screen GUI composite is usually the last draw. Put its
        // fragments in flight while the PPU finishes the HUD and polls the
        // preceding flip, even when the last batch is under 512 words.
        submitCommands(texture && texture->depthOffset && !device.target && chunk==6);
        if (texture) texture->lastUse = FlipState::next(device.serial);
        if (device.target) device.target->lastUse = FlipState::next(device.serial);
        device.cursor += quads ? span.advance : chunk;
        vertices += chunk;
        count -= chunk;
        ++device.counters.draws;
        device.counters.triangles += quads ? span.indices/3 : chunk/3;
    }
    return true;
}

bool draw(const State &state, const Vertex *vertices, size_t count, const Bias *bias)
{
    return drawBatch(state,vertices,count,bias,false);
}

bool drawScene(const State &state, const Vertex *vertices, size_t count, const Bias *bias)
{
    return drawBatch(state,vertices,count,bias,true);
}

bool drawQuads(const State &state, const Vertex *vertices, size_t count, bool scene)
{
    if (device.quadTable) return drawBatch<true>(state,vertices,count,nullptr,scene);
    if (!device.ready) return false;
    if (count>SIZE_MAX/sizeof(Vertex) || count%4 || (!vertices && count)) return fail("draw_range");
    return detail::quads::expand(vertices,count,[&](const Vertex *flat,unsigned n) {
        return drawBatch(state,flat,n,nullptr,scene);
    });
}

bool primeDepth(const State& state,const Vertex* vertices,size_t count)
{
    if (!device.ready || !reserve(8)) return false;
    // The normal draw must win LESS even on a previously empty pixel.
    // Push the auxiliary depth toward the far plane without changing
    // XY, clipping or the depth used by the regular color pass.
    auto depth=state;
    depth.nearDepth=.125f;
    depth.texture=0;
    rsxSetColorMask(display.context,0);
    const bool ok=drawBatch(depth,vertices,count,nullptr,false);
    if (!reserve(8)) return false;
    rsxSetColorMask(display.context,GCM_COLOR_MASK_R|GCM_COLOR_MASK_G|GCM_COLOR_MASK_B|GCM_COLOR_MASK_A);
    return ok;
}

mesh::Stats mesh::stats() { return device.meshStats; }

mesh::Result mesh::draw(const State &state, const Source &source, const Transform &transform, bool scene)
{
    if (!device.ready) return Result::Failed;
    if (!source.count || source.count%3 || source.count>detail::vertices ||
        !source.pack || !source.data || !(state.nearDepth>=0 && state.farDepth>=state.nearDepth &&
        state.farDepth<=1)) return Result::Fallback;
    auto *texture=lookup(state.texture);
    if ((state.texture && !texture) || (texture && texture==device.target)) return Result::Fallback;
    const auto layout=gpu::detail::layout(state,{0,0,targetWidth(),targetHeight()},false);
    if (!layout.clip.w) return Result::Drawn;
    auto& cache=device.meshCache;
    auto *ctx=display.context;
    if (!device.meshStream) {
        device.meshStream=static_cast<Vertex*>(display.reserveLocal(detail::vertices*sizeof(Vertex),
                                                                   &device.meshOffset));
        if (!device.meshStream) return Result::Fallback;
        if (device.meshOffset%128) detail::useIndices=false;
        if (detail::useIndices) detail::writeIndices(device.meshStream);
    }
    const unsigned limit=detail::useIndices ? detail::compactLimit : detail::vertices;
    if (source.count>limit) return Result::Fallback;
    if (cache.resident(source)) {
        ++device.meshStats.hits;
    } else {
        ++device.meshStats.misses;
        if (!cache.fits(source.count,limit)) {
            if (!synchronize(false)) return Result::Failed;
            cache.reset();
            ++device.meshStats.wraps;
        }
        bool indexed=detail::useIndices && source.count>=192 && source.count%6==0;
        auto *out=device.meshStream+cache.used;
        if (!detail::uploadModel(source,out,indexed)) {
#ifndef NDEBUG
            ++device.rejectedModels;
#endif
            indexed=false;
            detail::uploadModel(source,out,false);
        }
        const unsigned before=cache.used;
        cache.insert(source,indexed);
        device.meshStats.uploaded+=(cache.used-before)*sizeof(Vertex);
        device.meshStats.used=cache.used*sizeof(Vertex);
        __asm__ volatile("sync" ::: "memory");
        if (!reserve(16)) return Result::Failed;
        rsxInvalidateVertexCache(ctx);
    }
    if (!reserveState(512, state, scene)) return Result::Failed;
    const auto path=detail::selectPath(device.fastMesh,texture!=nullptr,source,transform);
    bindState(state,layout,texture,texture && path!=MeshPath::Modulate,scene,true,path);
    if (path!=MeshPath::Standard) {
        rsxLoadVertexProgramParameterBlock(ctx,0,4,&transform.rows[0][0]);
        const unsigned rows=path==MeshPath::Modulate ? 3 : path==MeshPath::Direct ? 5 : 6;
        rsxLoadVertexProgramParameterBlock(ctx,7,rows,&transform.rows[7][0]);
    } else rsxLoadVertexProgramParameterBlock(ctx,0,13,&transform.rows[0][0]);
    const auto& entry=cache.find(source);
    const auto* visible=source.visible;
    if (visible && (!state.cullBack || !visible->valid(source.count))) visible=nullptr;
    unsigned start=entry.first, remaining=visible ? 0 : source.count, span=0;
#ifndef NDEBUG
    device.modelInputs+=source.count;
    if (visible) {
        device.skippedInputs+=source.count;
        device.extraSpans+=visible->size-1;
    }
#endif
    while (remaining || (visible && span<visible->size)) {
        if (!remaining) {
            const auto& range=visible->spans[span++];
            start=entry.first+(entry.indexed ? range.first/6*4 : range.first);
            remaining=range.count;
#ifndef NDEBUG
            device.skippedInputs-=remaining;
#endif
        }
        if (!reserve(256)) return Result::Failed;
        const unsigned chunk=remaining<streamSize ? remaining : streamSize;
#ifndef NDEBUG
        (entry.indexed ? device.indexedVertices : device.flatVertices)+=chunk;
        if (path!=MeshPath::Standard) device.identityInputs+=chunk;
        if (path==MeshPath::Direct) device.directInputs+=chunk;
        if (path==MeshPath::Modulate) device.modulateInputs+=chunk;
#endif
        device.touched = true;
        // At most 8 base words, 10 aligned index words and 192 batch words.
        const auto base=device.meshOffset+(entry.indexed ? start*sizeof(Vertex) : 0);
        if (device.meshBase!=base) bindMeshBase(base);
        if (entry.indexed) {
            rsxDrawIndexArray(ctx,GCM_TYPE_TRIANGLES,device.meshOffset+detail::tableOffset,
                              chunk,GCM_INDEX_TYPE_16B,GCM_LOCATION_RSX);
        } else rsxDrawVertexArray(ctx,GCM_TYPE_TRIANGLES,start,chunk);
        submitCommands();
        if (texture) texture->lastUse=FlipState::next(device.serial);
        if (device.target) device.target->lastUse=FlipState::next(device.serial);
        ++device.counters.draws;
        device.counters.triangles+=chunk/3;
        start+=entry.indexed ? chunk/6*4 : chunk;
        remaining-=chunk;
    }
    return Result::Drawn;
}

bool readTargetPixels(uint32_t handle, Rect rect, uint8_t *rgba, size_t pitch)
{
    if (!device.ready) return false;
    const Texture *t = lookup(handle);
    if (handle && (!t || !t->depthOffset)) return fail("read_handle", handle);
    const int w = t ? t->info.width : width(), h = t ? t->info.height : height();
    const uint32_t stride = t ? t->info.pitch : display.pitch;
    const uint32_t offset = t ? t->info.offset : display.color[device.buffers.back];
    if (!rgba || !detail::validRows(rect.w, rect.h, pitch) || rect.x < 0 || rect.y < 0 ||
        rect.x > w - rect.w || rect.y > h - rect.h) return fail("read_range");
    if (!synchronize(false)) return false;
    const uint8_t *base = static_cast<const uint8_t *>(display.memory.localAddress)
                        + offset;
    for (int y = 0; y < rect.h; ++y) {
        const auto *row = reinterpret_cast<const volatile uint32_t *>(base + (y + rect.y)*stride);
        for (int x = 0; x < rect.w; ++x)
            detail::unpack(row[x + rect.x], rgba + size_t(y)*pitch + x*4);
    }
    return true;
}

bool readPixels(Rect rect, uint8_t *rgba, size_t pitch)
{
    return readTargetPixels(device.target ? device.target->handle : 0, rect, rgba, pitch);
}

bool overlay(int x, int y, int scale, const char *text, uint32_t argb)
{
    if (!device.ready) return false;
    State state;
    state.scissorEnabled = true;
    return detail::textRuns(targetWidth(), targetHeight(), x, y, scale, text, [&](Rect rect) {
        state.scissor = rect;
        return clear(state, argb, true, false);
    });
}

#ifndef NDEBUG
bool counter(int x, int y, int scale, unsigned frame, uint32_t argb)
{
    char text[24];
    snprintf(text, sizeof(text), "FRAME %06u", frame);
    return overlay(x, y, scale, text, argb);
}
#endif

#if !defined(NDEBUG) || defined(BARONY_PS3_DEVTOOL)
template<class Consume>
static bool transferCurrent(Consume consume)
{
    if (!device.ready || !synchronize(false)) return false;
    // The capture area is disjoint from both command contexts.
    constexpr uint32_t bytes = detail::arena::mapping - detail::arena::scratch;
    static_assert(bytes == Display::kMiB / 2);
    if (!display.memory.ioAddress || display.memory.ioSize < detail::arena::mapping)
        return fail("capture_mapping");
    auto *scratch = reinterpret_cast<uint32_t *>(
        static_cast<uint8_t *>(display.memory.ioAddress) + detail::arena::scratch);
    uint32_t destination = 0;
    if (gcmAddressToOffset(scratch, &destination) || destination != detail::arena::scratch)
        return fail("capture_offset");
    const auto *t = device.target;
    const uint32_t source = t ? t->info.offset : display.color[device.buffers.back];
    const uint32_t pitch = t ? t->info.pitch : display.pitch;
    const uint32_t row = targetWidth() * 4;
    const auto transfer = [&](int y, int count) {
        if (!reserve(64)) return false;
        const uint32_t reference = display.control->ref + 1;
        __asm__ volatile("sync" ::: "memory");
        // Use the bounded, explicit transfer API. PSL1GHT dd4e8c9's
        // convenience rsxSetTransferData has an unsigned countdown in
        // its fallback loop and cannot complete for these pitches.
        rsxSetTransferDataMode(display.context, GCM_TRANSFER_LOCAL_TO_MAIN);
        rsxSetTransferDataFormat(display.context, pitch, row, row, count, 1, 1);
        rsxSetTransferDataOffset(display.context, destination, source + y*pitch);
        // A reference command idles the transfer engine before reporting
        // completion. Bound the wait instead of using blocking rsxFinish.
        rsxSetReferenceCommand(display.context, reference);
        rsxFlushBuffer(display.context);
        const uint64_t deadline = sysGetSystemTime() + 1500000;
        while (display.control->ref != reference) {
            if (uint64_t(sysGetSystemTime()) >= deadline)
                return fail("capture_timeout", reference, true);
            sysUsleep(100);
        }
        __asm__ volatile("sync" ::: "memory");
        return true;
    };
    return consume(scratch, bytes, transfer);
}
#endif

#ifdef BARONY_PS3_DEVTOOL
bool captureRgb(unsigned char *data, size_t capacity, unsigned &w, unsigned &h)
{
    w = h = 0;
    if (!device.ready || device.target || !device.touched || !data ||
        capacity < size_t(display.w) * display.h * 3) return false;
    if (!transferCurrent([&](uint32_t *scratch, size_t bytes, auto transfer) {
        return detail::readRgb(display.w, display.h, scratch, bytes, transfer,
                               nullptr, data, capacity);
    })) return false;
    w = display.w;
    h = display.h;
    return true;
}
#endif

#ifndef NDEBUG
static bool captureCurrent(const char *path)
{
    return transferCurrent([&](uint32_t *scratch, size_t bytes, auto transfer) {
        const uint64_t begin = sysGetSystemTime();
        const bool ok = path
            ? detail::writePpm(path, targetWidth(), targetHeight(), scratch, bytes, transfer)
            : device.deferred.grab(targetWidth(), targetHeight(), scratch, bytes, transfer);
        printf("gpu %s=%d size=%dx%d us=%llu\n", path ? "capture" : "capture_deferred",
               ok, targetWidth(), targetHeight(),
               (unsigned long long)(sysGetSystemTime() - begin));
        return ok;
    });
}

bool capture(const char *path)
{
    return path && *path && captureCurrent(path);
}

bool captureDeferred()
{
    return !device.deferred.pending() && captureCurrent(nullptr);
}

bool saveDeferred(const char *path)
{
    if (!device.deferred.pending() || !path || !*path) return false;
    const uint64_t begin = sysGetSystemTime();
    const bool ok = device.deferred.save(path);
    printf("gpu save_deferred=%d us=%llu\n", ok, (unsigned long long)(sysGetSystemTime()-begin));
    return ok;
}
#endif

bool betweenFrames()
{
    return device.ready && !device.target && !device.touched;
}

bool repeatFrame()
{
    if (!betweenFrames() || !reserve(64)) return false;
    // The last submitted surface is read-only here. Use the explicit copy
    // commands (as in transferCurrent) and order the following 3D clears
    // after the copy. No CPU readback or extra full-size texture.
    auto *ctx = display.context;
    // With three buffers the previous color writes may still be in
    // flight. Order the copy engine behind their backend completion.
    if (device.buffers.triple && detail::flipState.pending)
        rsxSetWaitLabel(ctx, Display::kFence, device.serial);
    rsxSetTransferDataMode(ctx, GCM_TRANSFER_LOCAL_TO_LOCAL);
    rsxSetTransferDataFormat(ctx, display.pitch, display.pitch, display.w * 4, display.h, 1, 1);
    rsxSetTransferDataOffset(ctx, display.color[device.buffers.back], display.color[device.buffers.submitted]);
    rsxSetReferenceCommand(ctx, display.control->ref + 1);
    device.commands.reset();
    device.touched = true;
    return true;
}

bool present()
{
    if (device.target) return fail("present_offscreen");
    auto& flip = detail::flipState;
    if (flip.enabled) {
        if (!device.ready) return false;
        if (flip.stream && flip.pending) {
#ifndef NDEBUG
            ++flip.atPresent;
#endif
            if (!finishFlip()) return false;
        }
        if (device.previousHead) return fail("flip_retirement", device.previousHead, true);
        // Rewind before WaitFlip when there is too little room for a
        // dense frame. Per-command GET checks still cover bigger frames.
        const unsigned headroom = detail::arena::capacity > 65536 ? 32768 : 12288;
        if (!reserve(flip.stream ? headroom : 256)) return false;
#ifndef NDEBUG
        const uint64_t queued = sysGetSystemTime();
#endif
        const uint32_t serial = FlipState::next(device.serial);
        if (device.buffers.triple && !device.flipStamp) {
            const auto baseline=gcmGetLastFlipTime();
            if (baseline>0) device.flipStamp=baseline;
        }
        const int rc = display.queueFlip(device.buffers.back, serial, device.buffers.triple);
        if (rc) return fail("flip", rc, true);
#ifndef NDEBUG
        flip.submit(queued);
        device.eyeWidth = device.tone.width = detail::toneEntries;
#else
        flip.pending = true;
#endif
        device.buffers.advance();
        device.touched = false;
        if (flip.stream) {
            // The previous lane has already drained. Retire only the lane
            // just submitted when its own label completes. No extra VRAM.
            device.serial = serial;
            device.previousHead = device.retiredHead;
            device.retiredHead = 0;
            device.submitted = display.context->current;
            device.cursor = 0;
            return beginFrame();
        }
        return true;
    }
#ifndef NDEBUG
    device.eyeWidth = detail::toneEntries;
#endif
    if (!device.ready || !synchronize(true)) return false;
    device.buffers.advance();
    return beginFrame();
}

void shutdown()
{
#ifndef NDEBUG
    device.deferred.discard();
    if (device.ready && device.modelInputs) {
        std::printf("BNY_MESH fast=%u identity=%llu submitted=%llu direct=%llu modulate=%llu\n",
                    unsigned(device.fastMesh),static_cast<unsigned long long>(device.identityInputs),
                    static_cast<unsigned long long>(device.modelInputs-device.skippedInputs),
                    static_cast<unsigned long long>(device.directInputs),
                    static_cast<unsigned long long>(device.modulateInputs));
        std::printf("BNY_FACES skipped=%llu inputs=%llu extra=%llu\n",
                    static_cast<unsigned long long>(device.skippedInputs),
                    static_cast<unsigned long long>(device.modelInputs),
                    static_cast<unsigned long long>(device.extraSpans));
    }
    if (device.ready && mesh::detail::useIndices) {
        std::printf("BNY_INDEX indexed=%llu flat=%llu rejected=%u saved=%llu\n",
                    static_cast<unsigned long long>(device.indexedVertices),
                    static_cast<unsigned long long>(device.flatVertices), device.rejectedModels,
                    static_cast<unsigned long long>(device.indexedVertices/3));
    }
    if (device.ready && detail::samplerState.enabled) {
        const auto& s = detail::samplerState;
        std::printf("BNY_SAMPLER descriptors=%llu kept=%llu words=%llu\n",
            static_cast<unsigned long long>(s.descriptors),
            static_cast<unsigned long long>(s.kept),
            static_cast<unsigned long long>(6*s.kept));
        std::fflush(stdout);
    }
#endif
    if (!device.ready || !synchronize(false)) return;
#ifndef NDEBUG
    const auto& t = detail::flipState;
    if (t.stream) {
        std::printf("BNY_WRAP all=%u guarded=%u drains=%u\n",
            display.wraps,device.asyncWraps,device.wrapDrains);
        std::printf("BNY_STREAM present=%u update=%u fence=%u allocation=%u\n",
                    t.atPresent,t.atUpdate,t.atFence,t.atAllocation);
    }
    if (t.enabled) {
        std::printf("BNY_FLIP drained=%u completed=%u\n", t.submitted, t.completed);
        std::fflush(stdout);
    }
#endif
    for (unsigned i = 1; i <= slots; ++i) {
        if (device.textures[i].handle) reclaim(i);
    }
    // The GCM mapping and last visible buffer survive until process exit.
    device.ready = false;
}
} // namespace barony::gpu
