#pragma once
#include "render.hpp"
#include "gpu/mesh.hpp"
#include "voxel_faces.hpp"
#include "roof_models.hpp"
#include "voxel_cache.hpp"
#include "metrics/scene_check.hpp"
#include "metrics/render_cost.hpp"
#include "src/engine/voxel_mesh.hpp"
#if defined(__PPU__) && defined(__ALTIVEC__)
#include <altivec.h>
#undef vector
#undef bool
#undef pixel
#endif

namespace barony::render::models {
inline void lightTexels(const float* in,unsigned char* out,size_t count) {
    size_t i=0;
#if defined(__PPU__) && defined(__ALTIVEC__)
    // VMX loads/stores round the address down. Keep unaligned inputs
    // and the last one to three pixels on the scalar path.
    if(!((uintptr_t(in)|uintptr_t(out))&15)) {
        const auto convert=[](const float* p) {
            const auto v=vec_min(vec_max(vec_ld(0,p),vec_splats(0.f)),vec_splats(1.f));
            return vec_ctu(vec_madd(v,vec_splats(255.f),vec_splats(.5f)),0);
        };
        for(;i+16<=count;i+=16) {
            const auto a=vec_pack(convert(in+i),convert(in+i+4));
            const auto b=vec_pack(convert(in+i+8),convert(in+i+12));
            vec_st(vec_pack(a,b),0,out+i);
        }
    }
#endif
    for(;i<count;++i) out[i]=channel(in[i]);
}

inline float opacity(const Program& program) {
    if(!program.dithered) return 1.f;
    const float a=program.u[Dither][0];
    return a<=1 ? (a==1?.5f:a*a) : 1-1/(a*a);
}
inline void pack(const void *data,unsigned first,unsigned count,gpu::mesh::Vertex *out) {
    const auto &view=*static_cast<const voxels::View*>(data);
    for(unsigned i=0;i<count;++i) {
        auto v=view.vertex(first+i);
        out[i]={v.x,v.y,v.z,1,v.r,v.g,v.b,1};
    }
}
inline Values product(const Values &a,const Values &b) {
    Values c;
    for(int col=0;col<4;++col) for(int row=0;row<4;++row)
        for(int k=0;k<4;++k) c[col*4+row]+=a[k*4+row]*b[col*4+k];
    return c;
}
inline gpu::mesh::Transform transform(const Program& program,bool textured,const Values& mvp,
                                      const scenery::Entry* cached=nullptr) {
    const auto *u=program.u;
    gpu::mesh::Transform out;
    auto &c=out.rows;
    if(textured) {
        if(cached) std::memcpy(c+7,cached->light,sizeof cached->light);
        else scenery::lightRows(c+7,u[Model],u[MapDims]);
    }
    // The register block consists of row vectors. OpenGL uniforms are column-major.
    for(int i=0;i<4;++i) {
        for(int j=0;j<4;++j) c[i][j]=mvp[4*j+i];
        if(i<3) for(int j=0;j<3;++j) c[4+i][j]=u[Remap][4*j+i];
        c[9][i]=u[Factor][i];
        if(textured) {
            c[10][i]=u[Light][i];
            c[11][i]=u[Add][i];
        } else {
            c[9][i]*=u[Light][i];
            c[12][i]=u[Add][i];
        }
    }
    const float a=opacity(program);
    c[9][3]*=a;
    c[11][3]*=a;
    c[12][3]*=a;
    return out;
}
inline gpu::mesh::Result draw(State state,const Program& p,const voxels::View& view,
                              Texture *light,bool scene,const Values& mvp) {
    const auto *u=p.u;
    if(u[FogDistance][0]>0 && u[FogColor][3]!=0) return gpu::mesh::Result::Fallback;
    if(!p.bright) {
        if(!light || light->light.empty() || u[MapDims][0]<=0 || u[MapDims][1]<=0)
            return gpu::mesh::Result::Fallback;
        if(!light->device) {
            // The upload lives through the last draw for this camera, and
            // glTexImage2D retires it through the normal texture fence.
            Bytes texels(light->light.size());
            lightTexels(light->light.data(),texels.data(),texels.size());
            light->device=gpu::upload(light->w,light->h,texels.data(),light->w*4);
            if(!light->device) return gpu::mesh::Result::Fallback;
        }
        state.texture=light->device;
        state.linear=true;
        state.repeat=false;
    }
    gpu::mesh::Source source{ctx.array,voxels::store.revision(),view.vertexCount(),&view,pack};
    source.unitAlpha=!scene_check::reference;
    auto* cached=scenery::lookup(source,state,!p.bright,u[Model]);
    const bool repeat=cached && cached->prepare(source,state,u,mvp);
    if(repeat && cached->hidden) return gpu::mesh::Result::Drawn;
    uint64_t mask=0;
    if(!repeat && !scene_check::reference && roof::layer.ready) {
        BNY_RENDER_TIMER(Blocks);
        mask=roof::hiddenBlocks(state,view,source.slot,source.revision,u[Model].v);
        if(mask) {
            const unsigned groups=1+(view.count-1)/roof::Blocks::stride;
            if(mask==(UINT64_MAX>>(64-groups))) {
                if(cached) cached->hidden=true;
                return gpu::mesh::Result::Drawn;
            }
        }
    }
    const auto matrix=transform(p,!p.bright,mvp,cached);
    if(repeat) {
        if(cached->ranges.size) source.visible=&cached->ranges;
        BNY_RENDER_TIMER(MeshDraw);
        return gpu::mesh::draw(state,source,matrix,scene);
    }
    gpu::mesh::Slices slices;
    BNY_RENDER_TIMER(Faces);
    if(!scene_check::reference && faces::select(slices,state,view,source.slot,source.revision,matrix))
        source.visible=&slices;
    BNY_RENDER_END(Faces);
    gpu::mesh::Slices trimmed;
    if(mask) {
        BNY_RENDER_TIMER(Blocks);
        if(!source.visible) {
            slices.spans[0]={0,source.count};
            slices.size=1;
        }
        roof::trim(trimmed,slices,mask);
        if(!trimmed.size) {
            if(cached) cached->hidden=true;
            return gpu::mesh::Result::Drawn;
        }
        source.visible=&trimmed;
    }
    if(cached) {
        cached->hidden=false;
        if(source.visible) cached->ranges=*source.visible;
        else cached->ranges.size=0;
    }
    BNY_RENDER_TIMER(MeshDraw);
    return gpu::mesh::draw(state,source,matrix,scene);
}
}
