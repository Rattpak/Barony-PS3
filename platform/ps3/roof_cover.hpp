#pragma once
#include "roof_grid.hpp"
#include "gpu/gpu.hpp"
#ifdef __PPU__
#include "spu/dispatch.hpp"
#include "spu/roof.h"
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG)
#include "game.hpp"
#include "metrics/scene_check.hpp"
#include <cstdio>
#endif
#endif
#include <algorithm>
#include <cmath>
#include <cstring>

namespace barony::render::roof {
// Recover full, outward-facing 32x32 faces from the actual immutable
// chunk stream. Do not infer occlusion from collision tiles, or count a
// dithered, unsubmitted or partially populated chunk as a solid block.
struct Faces {
    uint64_t version=0;
    unsigned length=0, count=0;
    struct Entry { uint8_t x,z; uint16_t mask; } entries[64];
    void add(int x,int z,unsigned side) {
        if(unsigned(x)>=64 || unsigned(z)>=64 || !side || count>=64) return;
        if(count && entries[count-1].x==x && entries[count-1].z==z) {
            entries[count-1].mask|=side;
            return;
        }
        entries[count++]={uint8_t(x),uint8_t(z),uint16_t(side)};
    }
    void parse(const unsigned char* bytes,unsigned n,uint64_t stamp) {
        count=0; length=n; version=stamp;
        for(unsigned i=0;i+6<=n;i+=6) {
            float p[6][3];
            std::memcpy(p,bytes+i*12,sizeof p);
            if(std::memcmp(p[0],p[3],12) || std::memcmp(p[2],p[4],12)) continue;
            int a[3],b[3],low[3];
            unsigned d=0;
            for(;d<3;++d) {
                float v=(p[0][d]+(d==1?16.f:0.f))/32.f;
                const float u=p[1][d]-p[0][d],w=p[5][d]-p[0][d];
                if(!(v>=0 && v<=64 && v==int(v) &&
                  (u==0 || std::fabs(u)==32) && (w==0 || std::fabs(w)==32) &&
                  p[1][d]==p[0][d]+u && p[5][d]==p[0][d]+w && p[2][d]==p[0][d]+u+w)) break;
                a[d]=int(u)/32; b[d]=int(w)/32;
                low[d]=int(v)+std::min(0,a[d]+b[d]);
            }
            if(d!=3 || a[0]*a[0]+a[1]*a[1]+a[2]*a[2]!=1 ||
               b[0]*b[0]+b[1]*b[1]+b[2]*b[2]!=1) continue;
            const int x=a[1]*b[2]-a[2]*b[1], y=a[2]*b[0]-a[0]*b[2], z=a[0]*b[1]-a[1]*b[0];
            if(low[1]==1 && y==-1) add(low[0],low[2],Grid::Under);
            else if(low[1]==0 || low[1]==1) {
                const unsigned shift=8*low[1];
                if(x) add(low[0]-(x>0),low[2],(x>0?Grid::East:Grid::West)<<shift);
                if(z) add(low[0],low[2]-(z>0),(z>0?Grid::South:Grid::North)<<shift);
            }
        }
    }
};

// The frustum is convex. A camera ray ending at a screen pixel cannot
// pass through a column wholly outside one side plane. Mark these cells
// even if the associated chunk was never drawn. Never assume that an
// unsubmitted in-view cell contains an occluder.
struct Frustum {
    float matrix[16]{};
    unsigned width=0,height=0;
    Grid mask{};
    void compute(const float* m,unsigned w,unsigned h) {
        if(width==w && height==h && !std::memcmp(m,matrix,sizeof matrix)) return;
        std::memcpy(matrix,m,sizeof matrix);
        width=w; height=h;
        std::memset(mask.cells,0,sizeof mask.cells);
        // Support of the two storeys together, Y = [-16,48]. Each
        // row's excluded region is a prefix or suffix. Retain four
        // clip units of safety at the border, including the far end.
        for(unsigned row=0;row<2;++row) for(float sign:{-1.f,1.f}) {
            const float a=m[3]+sign*m[row], b=m[7]+sign*m[4+row];
            const float c=m[11]+sign*m[8+row], d=m[15]+sign*m[12+row];
            const float base=d+16*b+32*std::fabs(b)+32*std::max(a,0.f)+4;
            constexpr unsigned sides=Grid::North|Grid::South|Grid::East|Grid::West;
            for(unsigned x=0;x<w;++x) {
                const float value=base+32*x*a;
                if(c<0) {
                    for(unsigned z=h;z && value+32*(z-1)*c<0;--z)
                        mask.cells[x][z-1]=sides|(sides<<8)|Grid::Under;
                } else {
                    for(unsigned z=0;z<h && value+32*(z+1)*c<0;++z)
                        mask.cells[x][z]=sides|(sides<<8)|Grid::Under;
                }
            }
        }
    }
};

struct Layer {
    bool recording=false, ready=false;
    unsigned width=0,height=0;
    float x=0,y=0,z=0;
    gpu::Rect viewport{};
    Grid grid{},previous{},solution{};
    Faces cache[256]{};
    unsigned generation=0;
    bool valid=false;
#ifdef __PPU__
    bool pending=false;
    void resolve() {
        if(!pending) return;
        pending=false;
        const bool done=spu::finish(0);
        if(done) {
            std::memcpy(solution.cells,spu::output(),width*sizeof solution.cells[0]);
            solution.width=width;
            solution.height=height;
        } else {
            solution=grid;
            solution.solve(width,height,x,z);
        }
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG)
        static unsigned n=0,used=0,bad=0,checks=0;
        ++n;
        if(done) {
            ++used;
            if(used<=4 || used%60==0 || scene_check::request>=0) {
                ++checks;
                grid.solve(width,height,x,z);
                for(unsigned i=0;i<width;++i)
                    if(std::memcmp(grid.cells[i],solution.cells[i],height*sizeof grid.cells[0][0])) {
                        ++bad;
                        scene_check::failed=true;
                        solution=grid;
                        break;
                    }
            }
        }
        if(n==1 || n%60==0 || scene_check::request>=0 || bad) {
            char line[128];
            std::snprintf(line,sizeof line,"BNY_ROOF jobs=%u used=%u checked=%u bad=%u\n",n,used,checks,bad);
            platform::log(line);
        }
#endif
    }
#endif
    void reset(){
#ifdef __PPU__
        // A view without ceiling models can still reuse a completed
        // proof on the next frame. Never wait here for a late result.
        if(pending) {
            if(spu::done()) resolve();
            else {
                spu::finish(0);
                pending=valid=false;
            }
        }
#endif
        recording=ready=false;
    }
    void begin(unsigned w,unsigned h,float tx,float ty,float tz,const float* m=nullptr) {
        reset();
        if(!w || !h || w>64 || h>64 || !(tx>0 && tx<w && tz>0 && tz<h &&
            ty>=-8 && ty<=8)) return;
        if(tx!=x || ty!=y || tz!=z || w!=width || h!=height) valid=false;
        width=w; height=h; x=tx; y=ty; z=tz;
        if(m) {
            static Frustum frustum;
            frustum.compute(m,w,h);
            std::memcpy(grid.cells,frustum.mask.cells,sizeof grid.cells);
        } else std::memset(grid.cells,0,sizeof grid.cells);
        viewport={};
        recording=true;
    }
    void record(const gpu::State& s,const unsigned char* bytes,unsigned n,uint64_t version,unsigned vao) {
        if(!recording || !version || s.frontCW || s.blend || s.alphaTest ||
           !s.depthTest || !s.depthWrite || s.nearDepth!=0 || s.farDepth!=1 ||
           s.viewport.w<1280 || s.viewport.h<720 ||
           (s.scissorEnabled && std::memcmp(&s.scissor,&s.viewport,sizeof viewport)) ||
           (viewport.w && std::memcmp(&viewport,&s.viewport,sizeof viewport))) return;
        viewport=s.viewport;
        // Three buffer names normally follow each chunk VAO.
        auto& f=cache[(vao/4)%256];
        if(f.version!=version || f.length!=n) f.parse(bytes,n,version);
        for(unsigned i=0;i<f.count;++i) {
            const auto e=f.entries[i];
            grid.cells[e.x][e.z]|=e.mask;
        }
    }
    void finish() {
        if(!recording) return;
        recording=false;
        if(!viewport.w) return;
        if(!valid || std::memcmp(grid.cells,previous.cells,sizeof grid.cells)) {
            std::memcpy(previous.cells,grid.cells,sizeof grid.cells);
            ++generation;
            valid=true;
#ifdef __PPU__
            // Keep the worker busy while the PPU draws other entities.
            // A late job never stalls the first roof model.
            if(spu::ready()) {
                const auto job=roof_job(width,height,x,z);
                const unsigned bytes=width*sizeof grid.cells[0];
                std::memcpy(spu::input(),grid.cells,bytes);
                pending=spu::submit(1,bytes,bytes,&job,sizeof job);
                if(pending) {
                    ready=true;
                    return;
                }
            }
#endif
            solution=grid;
            solution.solve(width,height,x,z);
        }
        ready=true;
    }
};
inline Layer layer;
} // namespace barony::render::roof
