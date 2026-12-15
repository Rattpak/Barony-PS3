#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __SPU__
#include <spu_intrinsics.h>
#endif

// Each input describes a real 32x32 quad. The center is in half tiles,
// with Y biased by eight. Only the signed normal of vertical walls is
// needed. A row describes one original, immutable chunk draw.
enum { BARONY_WORLD=-3, WORLD_ROWS=64, WORLD_FACES=64 };
typedef struct {
    int kind;
    float plane[5][4]; // four padded side planes, then homogeneous W
    float eyeX,eyeZ;
    unsigned char count[WORLD_ROWS];
    unsigned char groups[64]; // previous frame, one bit per eight Z cells
    float farW;
} WorldJob;
typedef struct { uint32_t face[WORLD_ROWS][WORLD_FACES]; } WorldPacket;

// These cells are camera tests only. A draw must first prove that its actual
// transformed mesh fits the matching envelope and its view still agrees.
enum { WORLD_OUT=1, WORLD_IN=2, WORLD_PILLAR_SHIFT=2 };
typedef struct { unsigned char flags[64][64]; } WorldFrustum;

typedef float WorldFloat4 __attribute__((vector_size(16)));
typedef int32_t WorldInt4 __attribute__((vector_size(16)));
static inline WorldFloat4 world_broadcast(float f) { return (WorldFloat4){f,f,f,f}; }
static inline void world_frustum(const WorldJob* p,WorldFrustum* out) {
    // Side planes are affine in X,Z. Fold each box's vertical center,
    // support radius and the four-unit safety margin into two thresholds.
    // Ceiling center Y=47, half-size (17,33,17); pillars Y=-16 (17,65,17).
    WorldFloat4 low[2][4],high[2][4],dx[5],dz[5],offset[5];
    for(unsigned i=0;i<5;++i) {
        const float* r=p->plane[i];
        dx[i]=world_broadcast(r[0]);
        dz[i]=world_broadcast(r[2]);
        const float xz=__builtin_fabsf(r[0])+__builtin_fabsf(r[2]);
        const float y=__builtin_fabsf(r[1]);
        const float pad=i==4 ? 0.f : xz+y+4.f;
        offset[i]=world_broadcast(r[3]+8.f*r[1]-pad);
        if(i==4) break;
        for(unsigned j=0;j<2;++j) {
            const float center=r[1]*(j ? -1.f : 47.f/16.f);
            const float extent=(17.f*xz+(j ? 65.f : 33.f)*y)/16.f+4.f;
            low[j][i]=world_broadcast(-center-extent);
            high[j][i]=world_broadcast(-center+extent);
        }
    }
    memset(out,0,sizeof *out);
    for(unsigned x=0;x<64;++x) {
        unsigned mask=p->groups[x];
        if(!mask) continue;
        WorldFloat4 base[5];
        for(unsigned i=0;i<5;++i)
            base[i]=world_broadcast((float)(2*x+1))*dx[i]+offset[i];
        for(;mask;mask&=mask-1) {
            const unsigned start=8u*__builtin_ctz(mask);
            for(unsigned z=start;z<start+8;z+=4) {
                const WorldFloat4 t=world_broadcast((float)(2*z))+(WorldFloat4){1,3,5,7};
                const WorldFloat4 w=t*dz[4]+base[4];
                // Every point is within 85 units of the Y=0 center in W.
                const WorldInt4 depth=(w>world_broadcast(96.f)) & (w<world_broadcast(p->farW));
                WorldInt4 in=depth,pin=depth,off={0,0,0,0},poff=off;
                for(unsigned i=0;i<4;++i) {
                    const WorldFloat4 d=t*dz[i]+base[i];
                    off|=d<low[0][i];  in&=d>high[0][i];
                    poff|=d<low[1][i]; pin&=d>high[1][i];
                }
                const WorldInt4 result=(off&(int)WORLD_OUT)|(in&(int)WORLD_IN)|
                    (poff&(WORLD_OUT<<WORLD_PILLAR_SHIFT))|(pin&(WORLD_IN<<WORLD_PILLAR_SHIFT));
                for(unsigned i=0;i<4;++i) out->flags[x][z+i]=(unsigned char)result[i];
            }
        }
    }
}

#ifdef __SPU__
static inline vec_float4 world_dot(const float* row,vec_float4 x,vec_float4 y,vec_float4 z) {
    return spu_madd(x,spu_splats(row[0]),spu_madd(y,spu_splats(row[1]),
                    spu_madd(z,spu_splats(row[2]),spu_splats(row[3]))));
}
static inline vec_uint4 world_test4(const WorldJob* p,vec_uint4 face) {
    const vec_uint4 bytes=spu_splats(255u);
    const vec_float4 x=spu_convtf(spu_rlmask(face,-24),0);
    const vec_float4 y=spu_convtf(spu_and(bytes,spu_rlmask(face,-16)),0);
    const vec_float4 z=spu_convtf(spu_and(bytes,spu_rlmask(face,-8)),0);
    const vec_uint4 side=spu_and(bytes,face);
    const vec_float4 zero=spu_splats(0.f);
    vec_uint4 drop=spu_splats(0u);
    for(unsigned i=0;i<4;++i)
        drop|=spu_cmpgt(zero,world_dot(p->plane[i],x,y,z));
    const vec_float4 w=world_dot(p->plane[4],x,y,z);
    const vec_float4 dx=x*spu_splats(16.f)-spu_splats(p->eyeX);
    const vec_float4 dz=z*spu_splats(16.f)-spu_splats(p->eyeZ);
    const vec_float4 guard=spu_splats(32.f)+w*w*spu_splats(1.f/8192.f);
    vec_uint4 back = (spu_cmpeq(side,1u)&spu_cmpgt(dx,guard)) |
                     (spu_cmpeq(side,2u)&spu_cmpgt(zero-dx,guard)) |
                     (spu_cmpeq(side,3u)&spu_cmpgt(dz,guard)) |
                     (spu_cmpeq(side,4u)&spu_cmpgt(zero-dz,guard));
    return drop | (back & spu_cmpgt(w,spu_splats(40.f)));
}
#else
static inline float world_dot(const float* row,float x,float y,float z) {
    return x*row[0]+(y*row[1]+(z*row[2]+row[3]));
}
static inline unsigned world_test(const WorldJob* p,uint32_t face) {
    const float x=face>>24,y=(face>>16)&255,z=(face>>8)&255;
    for(unsigned i=0;i<4;++i)
        if(world_dot(p->plane[i],x,y,z)<0) return 1;
    const float w=world_dot(p->plane[4],x,y,z);
    if(w<=40.f) return 0;
    const float dx=16*x-p->eyeX,dz=16*z-p->eyeZ;
    const float guard=32.f+w*w*(1.f/8192.f);
    switch(face&255) {
        case 1: return dx>guard;
        case 2: return -dx>guard;
        case 3: return dz>guard;
        case 4: return -dz>guard;
        default: return 0;
    }
}
#endif

static inline void world_solve(const WorldJob* p,const WorldPacket* in,WorldPacket* out) {
    for(unsigned row=0;row<WORLD_ROWS;++row) {
        const unsigned n=p->count[row];
#ifdef __SPU__
        for(unsigned i=0;i<n;i+=4) {
            vec_uint4 face;
            memcpy(&face,in->face[row]+i,16);
            const vec_uint4 drop=world_test4(p,face);
            memcpy(out->face[row]+i,&drop,16);
        }
#else
        for(unsigned i=0;i<n;++i)
            out->face[row][i]=world_test(p,in->face[row][i]) ? UINT32_MAX : 0;
#endif
    }
}
