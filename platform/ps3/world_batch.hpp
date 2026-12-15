#pragma once
#include "spu/world.h"
#include "spu/dispatch.hpp"
#include <cmath>
#include <cstring>

namespace barony::render::world {

// Only accept the original six vertices ABC, ACD of a complete axis-
// aligned tile. The packed-quad plan has checked the duplicate A and C.
inline uint32_t encode(const unsigned char* bytes) {
    float p[6][3];
    std::memcpy(p,bytes,sizeof p);
    int u[3],v[3];
    unsigned center[3];
    for(unsigned k=0;k<3;++k) {
        const float a=p[0][k],b=p[1][k]-a,c=p[5][k]-a;
        const float lower=k==1 ? -80.f : 0.f, upper=k==1 ? 48.f : 2048.f;
        if(!(a>=lower && a<=upper && a==lower+32*int((a-lower)/32) &&
            (b==0 || std::fabs(b)==32) && (c==0 || std::fabs(c)==32) &&
            p[1][k]==a+b && p[5][k]==a+c && p[2][k]==a+b+c &&
            p[2][k]>=lower && p[2][k]<=upper)) return 0;
        u[k]=int(b)/32; v[k]=int(c)/32;
        center[k]=unsigned((a+.5f*(b+c))/16.f+(k==1 ? 8 : 0));
    }
    if(u[0]*u[0]+u[1]*u[1]+u[2]*u[2]!=1 ||
       v[0]*v[0]+v[1]*v[1]+v[2]*v[2]!=1 ||
       u[0]*v[0]+u[1]*v[1]+u[2]*v[2]) return 0;
    const int x=u[1]*v[2]-u[2]*v[1], z=u[0]*v[1]-u[1]*v[0];
    const unsigned side=x>0 ? 1 : x<0 ? 2 : z>0 ? 3 : z<0 ? 4 : 0;
    return (center[0]<<24)|(center[1]<<16)|(center[2]<<8)|side;
}

// Only ordinary perspective cameras, with a right-handed rotation and
// positive X/Y scales. Reject unusual uniform layouts before submitting.
inline bool prepare(WorldJob& job,const float* v,const float* p) {
    if(!(p[0]>=.5f && p[0]<=4.f && p[5]>=.5f && p[5]<=4.f &&
         p[11]==-1 && p[10]<=-1 && p[10]>=-1.1f && p[14]>=-5 && p[14]<=-3 &&
         v[3]==0 && v[7]==0 && v[11]==0 && v[15]==1)) return false;
    for(unsigned i=0;i<16;++i)
        if(i!=0 && i!=5 && i!=10 && i!=11 && i!=14 && p[i]!=0) return false;
    for(unsigned i=0;i<3;++i) {
        if(!(std::fabs(v[12+i])<=4096.f)) return false;
        for(unsigned j=i;j<3;++j) {
            float dot=0;
            for(unsigned k=0;k<3;++k) dot+=v[i*4+k]*v[j*4+k];
            if(!(std::fabs(dot-(i==j ? 1.f : 0.f))<.0001f)) return false;
        }
    }
    const float det=v[0]*(v[5]*v[10]-v[6]*v[9])+v[1]*(v[6]*v[8]-v[4]*v[10])+
                    v[2]*(v[4]*v[9]-v[5]*v[8]);
    if(!(det>.999f)) return false;

    job.kind=BARONY_WORLD;
    // R^-1 * -T. The orthogonality check above bounds error from using
    // the transpose to <3 units. A wall behind its own plane by <=32
    // units is retained. Leave another W^2/8192 units for distant, thin
    // projections, and never backface-test a cell crossing the eye/near
    // plane (W center >40, half-diagonal <28). Floors are two-sided here.
    job.eyeX=-(v[0]*v[12]+v[1]*v[13]+v[2]*v[14]);
    job.eyeZ=-(v[8]*v[12]+v[9]*v[13]+v[10]*v[14]);
    for(unsigned i=0;i<5;++i) {
        auto& r=job.plane[i];
        const unsigned row=i<2 ? 0 : 1;
        const float scale=i==4 ? 0.f : (i&1 ? -p[row*5] : p[row*5]);
        for(unsigned k=0;k<4;++k)
            r[k]=(k==3 ? 1.f : 16.f)*(scale*v[k*4+row]-v[k*4+2]);
        r[3]-=8.f*r[1]; // undo Y bias
        // The maximum of W +/- X or W +/- Y over a cube containing the
        // face. Four extra clip units cover both matrix orders and SPU
        // truncation (<0.2 at these bounds, even at scale 4 and |T|=4096).
        if(i!=4) r[3]+=std::fabs(r[0])+std::fabs(r[1])+std::fabs(r[2])+4.f;
    }
    return true;
}

// Exact tile center 16+32*n, n in [0,63]. Work on the stored bits so the
// common path needs no PPU float-to-integer round trip.
inline unsigned cell(const float& position) {
    uint32_t bits;
    std::memcpy(&bits,&position,sizeof bits);
    const unsigned exponent=bits>>23;
    if(exponent<131 || exponent>137) return 64;
    const unsigned shift=154-exponent;
    const uint32_t mantissa=(bits&0x7fffffu)|0x800000u;
    return (mantissa&((2u<<shift)-1))==(1u<<shift) ? mantissa>>(shift+1) : 64;
}

struct Batch {
    struct Key { uint64_t version=0; unsigned count=0; };
    Key keys[WORLD_ROWS]{};
    alignas(128) WorldPacket packet{};
    unsigned char counts[WORLD_ROWS]{}, submitted[WORLD_ROWS]{};
    unsigned quads=0, epoch=0;
    float view[16]{},proj[16]{};
    bool active=false,pending=false,valid=false,settle=false;
    unsigned char groups[64]{};
    alignas(128) WorldFrustum frustum{};
    bool observed=false,requested=false,retained=false;
    unsigned classify(const float* model,const float* v,const float* p,bool pillar) {
        const unsigned x=cell(model[12]),z=cell(model[14]);
        if(x>=64 || z>=64) return 0;
        observed=true;
        groups[x]|=1u<<(z/8);
        if(!retained) return 0;
        const unsigned code=(frustum.flags[x][z]>>(pillar ? WORLD_PILLAR_SHIFT : 0))&3;
        if(!code || std::memcmp(view,v,sizeof view) || std::memcmp(proj,p,sizeof proj)) return 0;
        return code;
    }
    void end() {
        if(pending) valid=spu::finish(0);
        if(valid && requested) {
            const auto* data=static_cast<const unsigned char*>(spu::output());
            std::memcpy(&frustum,data+sizeof(WorldPacket),sizeof frustum);
            retained=true;
        }
        pending=valid=active=requested=false;
    }
    void begin(const float* v,const float* p,unsigned context) {
        static_assert(sizeof(WorldPacket)<=spu::inputBytes &&
                      sizeof(WorldPacket)+sizeof(WorldFrustum)<=spu::outputBytes);
        end();
        if(epoch!=context) {
            for(auto& k:keys) k={};
            epoch=context;
            quads=0;
            retained=false;
        }
        WorldJob job{};
        if(!prepare(job,v,p)) { retained=false; return; }
        active=true;
        const bool moving=std::memcmp(view,v,sizeof view) || std::memcmp(proj,p,sizeof proj);
        if(moving) retained=false;
        // The first unchanged camera can retain a packed copy. Re-test
        // its exact set of chunks once, including newly revealed ones.
        if((moving || settle) && quads>=96 && spu::ready()) {
            std::memcpy(spu::input(),&packet,sizeof packet);
            std::memcpy(job.count,counts,sizeof counts);
            if(observed) {
                std::memcpy(job.groups,groups,sizeof groups);
                // For z_clip=-p[10]*W+p[14] leave at least .25 clip units
                // at the far plane plus the entire model's W excursion.
                const float slope=-p[10]-1.f;
                job.farW=slope>.0001f ? (-p[14]-.25f)/slope-96.f : 8192.f;
                requested=job.farW>0;
            }
            pending=spu::submit(1,sizeof packet,sizeof packet,&job,sizeof job);
            if(pending) std::memcpy(submitted,counts,sizeof counts);
        }
        settle=moving;
        if(observed) std::memset(groups,0,sizeof groups);
        observed=false;
        std::memcpy(view,v,sizeof view);
        std::memcpy(proj,p,sizeof proj);
        std::memset(counts,0,sizeof counts);
        quads=0;
    }

    // The worker owns the shared result area only until end(), before
    // the roof solver can start. Never spin waiting for an early chunk.
    const uint32_t* select(unsigned slot,const unsigned char* positions,uint64_t version,
                           unsigned n,const float* v,const float* p) {
        if(!active || slot>=WORLD_ROWS || !version || !n || n>WORLD_FACES) return nullptr;
        auto& key=keys[slot];
        if(key.version!=version || key.count!=n) {
            key={version,n};
            submitted[slot]=counts[slot]=0;
            for(unsigned i=0;i<n;++i) {
                const auto code=encode(positions+i*72);
                packet.face[slot][i]=code;
                if(!code) { packet.face[slot][n-1]=0; break; }
            }
        }
        if(!packet.face[slot][n-1]) return nullptr;
        if(!counts[slot]) {
            counts[slot]=static_cast<unsigned char>(n);
            quads+=n;
        }
        if((!pending && !valid) || submitted[slot]!=n || std::memcmp(view,v,sizeof view) ||
           std::memcmp(proj,p,sizeof proj)) return nullptr;
        if(pending && spu::done()) {
            pending=false;
            valid=spu::finish(0);
        }
        if(!valid) return nullptr;
        return static_cast<const WorldPacket*>(spu::output())->face[slot];
    }
};
inline Batch batch;
}
