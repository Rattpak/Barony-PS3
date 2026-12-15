#pragma once
#include "roof_cover.hpp"
#include "voxel_faces.hpp"
#include "spu/voxel.h"
#ifdef __PPU__
#include "voxel_batch.hpp"
#endif

namespace barony::render::roof {
#ifdef __PPU__
inline void startVoxels() {
    if(!layer.ready || voxelBatch.epoch==layer.generation) return;
    if(layer.pending) {
        if(!spu::done()) return;
        layer.resolve();
    }
    voxelBatch.begin(layer.generation,layer.x,layer.y,layer.z,layer.width,layer.height,layer.solution.cells);
}
#endif
// Bounds of consecutive groups of original quads. A rejected group is
// never replaced with a different surface. All remaining runs use the
// original vertex indices, diagonals, order, colors and shader inputs.
struct Blocks {
    static constexpr unsigned stride=96,limit=64;
    struct Box { float lo[3],hi[3]; } box[limit];
    unsigned revision=0,count=0;
    void build(voxels::View view,unsigned stamp) {
        count=0; revision=stamp;
        for(unsigned i=0;i<view.count;i+=stride) {
            auto& b=box[count++];
            for(unsigned k=0;k<3;++k) {
                int low=32767,high=-32768;
                for(unsigned j=i;j<std::min(i+stride,view.count);++j) {
                    const auto& q=view.data[j];
                    low=std::min(low,int(std::min(q.a[k],q.b[k])));
                    high=std::max(high,int(std::max(q.a[k],q.b[k])));
                }
                b.lo[k]=.5f*low; b.hi[k]=.5f*high;
            }
        }
    }
};

// Repeated ceiling pieces differ by translation and usually have one
// of four orientations. Share the bounds of each rotated mesh, including
// its first legal test distance. Match the full linear transform first.
struct Pose {
    using Section=VoxelSection;
    Section sections[Blocks::limit];
#ifdef __PPU__
    VoxelBatch::Span span;
#endif
    float linear[12]{},height=0;
    unsigned revision=0;
    bool valid=false;
    static constexpr float last=.97f;
    void prepare(const Layer& l,const Blocks& blocks,const float* m) {
        if(valid && height==l.y && revision==blocks.revision &&
           !std::memcmp(linear,m,sizeof linear)) return;
        std::memcpy(linear,m,sizeof linear);
#ifdef __PPU__
        span={};
#endif
        revision=blocks.revision; height=l.y; valid=true;
        for(unsigned i=0;i<blocks.count;++i) {
            const auto& b=blocks.box[i];
            float low[3],high[3];
            for(unsigned k=0;k<3;++k) {
                float a=k==1?47.f:0.f,h=a;
                for(unsigned j=0;j<3;++j) {
                    const float c=m[4*j+k];
                    a+=c*(c<0?b.hi[j]:b.lo[j]);
                    h+=c*(c<0?b.lo[j]:b.hi[j]);
                }
                low[k]=a; high[k]=h;
            }
            auto& s=sections[i];
            s.first=2;
            if(!(low[1]>16.5f && high[1]<=48.1f && high[0]-low[0]<32.32f &&
                 high[2]-low[2]<32.32f)) continue;
            s={(low[0]/32),(low[2]/32),(high[0]/32),(high[2]/32),
               (16.5f-l.y)/(low[1]-l.y)};
        }
    }
};

struct Instance {
#ifdef __PPU__
    unsigned index=0; // only used after a matching slot, revision and generation
#endif
    uint64_t hidden=0;
    unsigned generation=0,slot=0,revision=0;
    float model[16]{};
    // Test a cross-section between eye and box. Every ray to the box
    // passes through it. It is sufficient to find ONE section completely
    // inside proven occlusion. Missing a possible section costs time only.
    static bool obscured(const Layer& l,const Pose::Section& s,float x0,float z0) {
        // Require room before the model for depth separation. Allow
        // slack for transform rounding, projection and subpixel edges.
        constexpr float last=Pose::last,margin=.03f;
        const float first=s.first;
        if(!(first<=last && x0+s.x0>0 && z0+s.z0>0 &&
            x0+s.x1<l.width && z0+s.z1<l.height)) return false;
        const float dx=x0+s.x0-l.x,dz=z0+s.z0-l.z;
        const float ex=x0+s.x1-l.x,ez=z0+s.z1-l.z;
        for(unsigned step=0;step<4;++step) {
            const float t=first+(last-first)*(float(step)/3.f);
            const float left=l.x+t*dx-margin,top=l.z+t*dz-margin;
            if(left<0 || top<0) continue;
            const unsigned x=unsigned(left), z=unsigned(top);
            const auto& g=l.solution;
            if(!g.blocked(x,z)) continue;
            const unsigned endX=unsigned(l.x+t*ex+margin),endZ=unsigned(l.z+t*ez+margin);
            if(endX-x>1 || endZ-z>1) continue;
            if((x==endX || g.blocked(endX,z)) && (z==endZ || g.blocked(x,endZ)) &&
               g.blocked(endX,endZ)) return true;
        }
        return false;
    }
    uint64_t test(const Layer& l,const Blocks& blocks,unsigned id,const float* m) {
        const bool same=slot==id && revision==blocks.revision && !std::memcmp(model,m,sizeof model);
        if(generation==l.generation && same) return hidden;
#ifdef __PPU__
        const auto* result=same ? voxelBatch.get(generation,index) : nullptr;
#endif
        generation=l.generation; slot=id; revision=blocks.revision;
        std::memcpy(model,m,sizeof model);
        hidden=0;
        static Pose cache[4][4]{};
        const unsigned orientation=std::fabs(m[0])>.5f ? unsigned(m[0]<0) : 2u+unsigned(m[2]<0);
        auto& pose=cache[(id&0xffffffu)-1217u][orientation];
        pose.prepare(l,blocks,m);
#ifdef __PPU__
        index=voxelBatch.add(pose.span,pose.sections,blocks.count,m[12]/32,m[14]/32);
        if(result) {
            hidden=result->hidden;
            for(uint64_t bits=result->uncertain;bits;bits&=bits-1) {
                const unsigned i=__builtin_ctzll(bits);
                if(obscured(l,pose.sections[i],m[12]/32,m[14]/32)) hidden|=uint64_t(1)<<i;
            }
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG)
            static unsigned hits=0,checks=0,bad=0;
            ++hits;
            if(scene_check::request>=0) ++scene_check::voxelResults;
            if(hits<=8 || hits%61==0 || scene_check::request>=0) {
                uint64_t ref=0;
                ++checks;
                for(unsigned i=0;i<blocks.count;++i)
                    if(obscured(l,pose.sections[i],m[12]/32,m[14]/32)) ref|=uint64_t(1)<<i;
                if(ref!=hidden) {
                    scene_check::failed=true;
                    ++bad;
                    hidden=ref;
                }
            }
            if(hits==1 || hits%1000==0 || bad) {
                char line[112];
                std::snprintf(line,sizeof line,"BNY_VOXEL hits=%u checked=%u bad=%u batch=%u\n",
                              hits,checks,bad,voxelBatch.submitted);
                platform::log(line);
            }
#endif
            return hidden;
        }
#endif
        for(unsigned i=0;i<blocks.count;++i)
            if(obscured(l,pose.sections[i],m[12]/32,m[14]/32)) hidden|=uint64_t(1)<<i;
        return hidden;
    }
};

inline void trim(gpu::mesh::Slices& result,const gpu::mesh::Slices& source,uint64_t hidden) {
    constexpr unsigned stride=Blocks::stride*6;
    result.size=0;
    for(unsigned i=0;i<source.size;++i) {
        const auto span=source.spans[i];
        const unsigned end=span.first+span.count;
        // Consecutive retained groups always merge in append(). Visit only
        // the transitions, preserving the same gap decisions and endpoints.
        unsigned group=span.first/stride;
        const unsigned limit=(end-1)/stride;
        while(group<=limit) {
            uint64_t bits=hidden>>group;
            if(bits&1) {
                if(!~bits) break;
                group+=__builtin_ctzll(~bits);
                if(group>limit) break;
                bits=hidden>>group;
            }
            const unsigned begin=std::max(span.first,group*stride);
            group=bits ? group+__builtin_ctzll(bits) : limit+1;
            models::faces::append(result,begin,std::min(end,group*stride));
        }
    }
}

inline uint64_t hiddenBlocks(const gpu::State& state,voxels::View view,
                             unsigned slot,unsigned revision,const float* model) {
    const unsigned index=(slot&0xffffffu)-1217u;
    if(!layer.ready || index>=4 || !state.depthTest || state.nearDepth!=0 || state.farDepth!=1 ||
       std::memcmp(&layer.viewport,&state.viewport,sizeof state.viewport) ||
       view.count>Blocks::limit*Blocks::stride || !view.count) return 0;
    const float x=model[12]/32,z=model[14]/32;
    if(!(x>=0 && x<layer.width && z>=0 && z<layer.height && model[13]==47 &&
         model[3]==0 && model[7]==0 && model[11]==0 && model[15]==1 &&
         std::max(std::fabs(x-layer.x),std::fabs(z-layer.z))>=3)) return 0;
#ifdef __PPU__
    layer.resolve();
    startVoxels();
#endif
    static Blocks meshes[4]{};
    auto& blocks=meshes[index];
    if(!blocks.count || blocks.revision!=revision) blocks.build(view,revision);
    // Adjacent rows can collide with a column seventeen tiles away. Keep
    // the full key test, but give each tile its own prediction slot.
    static Instance instances[64][64]{};
    return instances[unsigned(x)][unsigned(z)].test(layer,blocks,slot,model);
}
} // namespace barony::render::roof
