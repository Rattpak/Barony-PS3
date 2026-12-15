#pragma once
#include "spu/voxel.h"
#include "spu/dispatch.hpp"
#include <cstring>

namespace barony::render::roof {
// Predict the candidates, never their visibility. Geometry from the last
// pass is tested against this pass's solved grid and eye. The caller must
// check the exact instance key before taking a result.
struct VoxelBatch {
    struct Span { unsigned epoch=0, begin=0; };
    unsigned epoch=0, previous=0, objects=0, sections=0, submitted=0;
    float height=0;
    bool pending=false, valid=false;
    alignas(128) VoxelPacket packet{};
    VoxelResult results[VOXEL_INSTANCES]{};

    void finish(bool retire=false) {
        if(!pending || (!retire && !spu::done())) return;
        pending=false;
        valid=spu::finish(0);
        if(valid) std::memcpy(results,spu::output(),submitted*sizeof(VoxelResult));
    }

    void begin(unsigned stamp,float x,float y,float z,unsigned w,unsigned h,const void* rows) {
        static_assert(sizeof(VoxelPacket)<=16384 && VOXEL_PAYLOAD+sizeof(VoxelPacket)<=spu::inputBytes);
        if(stamp==epoch) return;
        finish(true);
        valid=false;
        previous=epoch;
        epoch=stamp;
        submitted=0;
        if(objects>=4 && height==y && spu::ready()) {
            const unsigned bytes=sizeof packet.object+sections*sizeof(VoxelSection);
            const VoxelJob job={BARONY_VOXEL,w,h,objects,(bytes+15u)&~15u,x,z};
            auto* dst=static_cast<unsigned char*>(spu::input());
            const unsigned grid=w*128;
            std::memcpy(dst,rows,grid);
            std::memcpy(dst+VOXEL_PAYLOAD,&packet,job.bytes);
            pending=spu::submit(1,grid,objects*sizeof(VoxelResult),&job,sizeof job);
            if(pending) submitted=objects;
        }
        height=y;
        objects=sections=0;
    }

    unsigned add(Span& span,const VoxelSection* part,unsigned n,float x,float z) {
        if(objects>=VOXEL_INSTANCES || !n || n>64) return VOXEL_INSTANCES;
        if(span.epoch!=epoch) {
            if(sections+n>VOXEL_SECTIONS) return VOXEL_INSTANCES;
            span={epoch,sections};
            std::memcpy(packet.section+sections,part,n*sizeof(*part));
            sections+=n;
        }
        packet.object[objects]={x,z,span.begin,n};
        return objects++;
    }

    const VoxelResult* get(unsigned stamp,unsigned index) {
        if(stamp!=previous || index>=submitted) return nullptr;
        finish();
        return valid ? results+index : nullptr;
    }
};
inline VoxelBatch voxelBatch;
}
