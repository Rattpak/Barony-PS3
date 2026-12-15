#pragma once
#include "roof.h"
#ifdef __SPU__
#include <spu_intrinsics.h>
#endif

// The first DMA carries the solved grid. A second one fetches this frame's
// candidates, with sections shared between copies of the same oriented mesh.
enum { BARONY_VOXEL=-2, VOXEL_PAYLOAD=16384, VOXEL_INSTANCES=96, VOXEL_SECTIONS=720 };
typedef struct { int kind; unsigned w,h,count,bytes; float x,z; } VoxelJob;
typedef struct { float x0,z0,x1,z1,first; } VoxelSection;
typedef struct { float x,z; unsigned begin,count; } VoxelObject;
typedef struct {
    VoxelObject object[VOXEL_INSTANCES];
    VoxelSection section[VOXEL_SECTIONS];
} VoxelPacket;
typedef struct { uint64_t hidden, uncertain; } VoxelResult;

static inline int voxel_closed(const VoxelJob* job,const RoofCells* grid,unsigned x,unsigned z)
{
    return x<job->w && z<job->h && (grid->row[x][z]&0x4000);
}

// SPU single precision truncates. With coordinates in [0,64], the total
// error of adding the translation, interpolating t and projecting an edge
// is below .0002 tiles even allowing a rounding at every operation. If
// rounding could change *any* queried cell, defer that group to the PPU.
static inline int voxel_section(const VoxelJob* job,const RoofCells* grid,
                                const VoxelObject* o,const VoxelSection* s)
{
    const float a=s->first, last=.97f, guard=.0005f;
    if (!(a>=0 && a<=last)) return 0;
    const float x0=o->x+s->x0,z0=o->z+s->z0,x1=o->x+s->x1,z1=o->z+s->z1;
    if (!(x0>guard && z0>guard && x1<job->w-guard && z1<job->h-guard))
        return -1;
#ifdef __SPU__
    // Project all four edges together. Both sides of each interval must
    // round into the same cell before the worker can return a definite bit.
    const vec_float4 eye={job->x,job->z,job->x,job->z};
    const vec_float4 point={x0,z0,x1,z1};
    const vec_float4 margin={-.03f,-.03f,.03f,.03f};
    const vec_float4 delta=point-eye;
    const vec_float4 padding=spu_splats(guard);
#else
    const float dx=x0-job->x,dz=z0-job->z,ex=x1-job->x,ez=z1-job->z;
#endif
    for (unsigned i=0;i<4;++i) {
        const float t=a+(last-a)*(i*(1.f/3.f));
#ifdef __SPU__
        const vec_float4 edge=spu_madd(spu_splats(t),delta,eye)+margin;
        const vec_uint4 cell=spu_convtu(edge-padding,0);
        const vec_uint4 same=spu_cmpeq(cell,spu_convtu(edge+padding,0));
        const vec_uint4 safe=spu_and(same,spu_cmpgt(edge,padding));
        if (spu_extract(spu_gather(safe),0)!=15u) return -1;
        const unsigned x=spu_extract(cell,0),z=spu_extract(cell,1);
        const unsigned endX=spu_extract(cell,2),endZ=spu_extract(cell,3);
        if (!voxel_closed(job,grid,x,z)) continue;
#else
        const float left=job->x+t*dx-.03f,top=job->z+t*dz-.03f;
        const float right=job->x+t*ex+.03f,bottom=job->z+t*ez+.03f;
        if (left<-guard || top<-guard) continue;
        if (left<guard || top<guard) return -1;
        const unsigned x=(unsigned)left,z=(unsigned)top;
        if ((unsigned)(left-guard)!=(unsigned)(left+guard) ||
            (unsigned)(top-guard)!=(unsigned)(top+guard)) return -1;
        if (!voxel_closed(job,grid,x,z)) continue;
        const unsigned endX=(unsigned)right,endZ=(unsigned)bottom;
        if ((unsigned)(right-guard)!=(unsigned)(right+guard) ||
            (unsigned)(bottom-guard)!=(unsigned)(bottom+guard)) return -1;
#endif
        if (endX-x>1 || endZ-z>1) continue;
        if ((x==endX || voxel_closed(job,grid,endX,z)) &&
            (z==endZ || voxel_closed(job,grid,x,endZ)) &&
            voxel_closed(job,grid,endX,endZ)) return 1;
    }
    return 0;
}

static inline void voxel_solve(const VoxelJob* job,const RoofCells* grid,
                               const VoxelPacket* input,VoxelResult* out)
{
    for (unsigned i=0;i<job->count;++i) {
        const VoxelObject* o=&input->object[i];
        uint64_t hidden=0,uncertain=0;
        for (unsigned j=0;j<o->count;++j) {
            const int r=voxel_section(job,grid,o,&input->section[o->begin+j]);
            if (r>0) hidden|=UINT64_C(1)<<j;
            if (r<0) uncertain|=UINT64_C(1)<<j;
        }
        out[i].hidden=hidden;
        out[i].uncertain=uncertain;
    }
}
