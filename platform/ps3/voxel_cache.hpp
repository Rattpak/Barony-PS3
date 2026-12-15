#pragma once
#include "render.hpp"
#include "roof_models.hpp"

#ifndef BARONY_PS3_SCENERY_CACHE
#define BARONY_PS3_SCENERY_CACHE 1
#endif

namespace barony::render::models::scenery {
using gpu::mesh::Slices;

inline void lightRows(float (*rows)[4],const Values& model,const Values& dims) {
    for(unsigned i=0;i<4;++i) {
        rows[0][i]=model[4*i]/(32.f*dims[0]);
        rows[1][i]=model[4*i+2]/(32.f*dims[1]);
    }
}

// The six Labyrinth pillar and ceiling models occur at multiple positions
// per frame. Keep their immutable lightmap coordinates across camera motion,
// but only reuse visibility when the complete projection matches as well.
struct alignas(128) Entry {
    unsigned slot,revision,count,generation;
    float dims[2];
    Values model;
    float light[2][4];
    bool clockwise,roofReady;
    Values mvp;
    Rect viewport;
    Slices ranges;
    bool hidden;

    bool prepare(const gpu::mesh::Source& source,const State& state,const Values* u,
                 const Values& current) {
        const auto& layer=roof::layer;
        const bool ready=layer.ready && !std::memcmp(&layer.viewport,&state.viewport,sizeof viewport);
        const bool same=slot==source.slot && revision==source.revision && count==source.count &&
            !std::memcmp(model.v,u[Model].v,sizeof model.v) &&
            !std::memcmp(dims,u[MapDims].v,sizeof dims);
        if(!same) {
            slot=source.slot; revision=source.revision; count=source.count;
            model=u[Model];
            std::memcpy(dims,u[MapDims].v,sizeof dims);
            lightRows(light,model,u[MapDims]);
        } else if(generation==layer.generation && clockwise==state.frontCW && roofReady==ready &&
                  !std::memcmp(mvp.v,current.v,sizeof mvp.v) &&
                  !std::memcmp(&viewport,&state.viewport,sizeof viewport)) {
            return true;
        }
        generation=layer.generation;
        clockwise=state.frontCW; roofReady=ready;
        mvp=current; viewport=state.viewport;
        return false;
    }
};
static_assert(sizeof(Entry)==256);

// Hash the translation into nearby 32-unit cells without a PPU float-to-int
// transfer. Collisions, negative positions and unusual transforms are safe
// because prepare compares all sixteen model components bit for bit.
inline unsigned cell(const float& x) {
    uint32_t bits;
    std::memcpy(&bits,&x,sizeof bits);
    const unsigned shift=(127+23+5-(bits>>23))&31;
    return ((bits&0x7fffff)|0x800000)>>shift;
}

inline Entry* lookup(const gpu::mesh::Source& source,const State& state,
                     bool textured,const Values& model) {
    const unsigned type=(source.slot&0xffffffu)-1215;
    // Match every depth and cull condition used by faces and roof. The
    // lightmap texture, blend and material do not affect the chosen ranges.
    if(!BARONY_PS3_SCENERY_CACHE || type>=6 || source.count<1024*6 || !source.unitAlpha ||
       !textured || !state.cullBack || !state.depthTest || state.nearDepth!=0 || state.farDepth!=1)
        return nullptr;
    // One byte per 32-unit cell directs repeated draws to a dense working
    // set. Keep pillars and roofs separate even when they share an X/Z.
    // Recycling an entry only invalidates its old hint. Entry::prepare
    // still compares the mesh, pose and projection before reusing ranges.
    static Entry entries[256]{};
    static uint8_t slots[8192]{};
    static uint16_t owner[256]{};
    static unsigned next=0;
    const unsigned key=((cell(model.v[12])&63u)<<6) | (cell(model.v[14])&63u) |
                       (type<2 ? 4096u : 0u);
    auto& slot=slots[key];
    if(owner[slot]!=key+1) {
        slot=uint8_t(next++);
        owner[slot]=uint16_t(key+1);
    }
    return &entries[slot];
}
} // namespace barony::render::models::scenery
