#pragma once
#include "gpu.hpp"

namespace barony::gpu::detail {

// Counts command-buffer work separately from backend label waits. Flushing
// makes recorded commands available to RSX. It does not retire any storage.
struct QueueStats {
    uint32_t kicks, wraps;
    uint64_t waitUs;
};
inline QueueStats queueStats{};

struct SamplerState {
#ifndef NDEBUG
    bool enabled = true;
    uint64_t descriptors = 0, kept = 0;
#else
    static constexpr bool enabled = true;
#endif
};
inline SamplerState samplerState;

class CommandState {
    State previous{};
    Rect clip{};
    unsigned variant=0;
    bool valid=false;
    static bool same(const Rect& a,const Rect& b) {
        return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h;
    }
public:
    enum : unsigned {
        Viewport=1, Scissor=2, Depth=4, Cull=8, Blend=16,
        Alpha=32, Shader=64, Sampler=128, All=255,
        // Keep this out of All. The first draw after a reset must always
        // establish a complete sampler before a descriptor-only change.
        KeepControls=256,
    };
    void reset(){valid=false;}
    unsigned changes(const State& s,Rect resolved,bool bias,bool scene,bool mesh,bool dirty) {
        const unsigned next=(s.texture!=0) | (unsigned(bias)<<1) |
            (unsigned(scene)<<2) | (unsigned(mesh)<<3);
        unsigned mask=All;
        if(valid) {
            const auto& p=previous;
            mask=0;
            if(!same(s.viewport,p.viewport) || s.nearDepth!=p.nearDepth ||
               s.farDepth!=p.farDepth) mask|=Viewport;
            if(!same(clip,resolved)) mask|=Scissor;
            if(s.depthTest!=p.depthTest || s.depthWrite!=p.depthWrite) mask|=Depth;
            if(s.cullBack!=p.cullBack || s.frontCW!=p.frontCW) mask|=Cull;
            if(s.blend!=p.blend || s.alphaBlend!=p.alphaBlend) mask|=Blend;
            if(s.alphaTest!=p.alphaTest) mask|=Alpha;
            if(next!=variant) mask|=Shader;
            if(s.texture!=p.texture || s.linear!=p.linear || s.repeat!=p.repeat ||
               (s.texture && dirty)) mask|=Sampler;
            if(samplerState.enabled && !dirty && s.texture && p.texture &&
               s.texture!=p.texture && next==variant &&
               s.linear==p.linear && s.repeat==p.repeat) mask|=KeepControls;
        }
        previous=s;
        clip=resolved;
        variant=next;
        valid=true;
        return mask;
    }
};

} // namespace barony::gpu::detail
