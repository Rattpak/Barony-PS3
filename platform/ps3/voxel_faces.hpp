#pragma once
#include "gpu/mesh.hpp"
#include "src/engine/voxel_mesh.hpp"
#include <cmath>

namespace barony::render::models::faces {

struct Groups {
    unsigned start[7];
    float radius[3];
};

// Builder emits six ordered sweeps. The first occupied plane in each
// sweep is the outermost one. A nonempty model has all six directions.
inline Groups partition(voxels::View view) {
    Groups g{};
    for(unsigned i=1;i<6;++i) {
        const auto* at=std::lower_bound(view.data+g.start[i-1],view.data+view.count,i,
            [](const voxels::Quad& q,unsigned side){return q.side<side;});
        g.start[i]=unsigned(at-view.data);
        if(g.start[i]==view.count || g.start[i]==g.start[i-1]) return {};
    }
    g.start[6]=view.count;
    constexpr unsigned axes[]={0,2,1};
    for(unsigned i=0;i<3;++i) {
        const unsigned axis=axes[i];
        const int a=view.data[g.start[2*i]].a[axis], b=view.data[g.start[2*i+1]].a[axis];
        g.radius[axis]=.5f*std::max(std::abs(a),std::abs(b));
    }
    return g;
}

inline const Groups& cached(unsigned slot,unsigned revision,voxels::View view) {
    struct Entry { unsigned slot,revision; Groups groups; };
    static Entry cache[512]{};
    auto& e=cache[slot%512];
    if(e.slot!=slot || e.revision!=revision) e={slot,revision,partition(view)};
    return e.groups;
}

struct Column { float x,y,w; };
inline float det(Column a,Column b,Column c) {
    return a.x*(b.y*c.w-b.w*c.y)+a.y*(b.w*c.x-b.x*c.w)+a.w*(b.x*c.y-b.y*c.x);
}

// Signed projected area, before dividing by the three positive W values.
// For an X-normal face the determinant per unit area is
// det(T,Y,Z) + planeX * det(X,Y,Z), with cyclic permutations for Y and Z.
// Bound the plane term for the whole axis. Keep both sides near tangency,
// on a non-finite transform or if any part could cross the eye.
inline unsigned backfaces(const Groups& g,const gpu::mesh::Transform& transform,bool cw) {
    const auto& m=transform.rows;
    const auto column=[&](unsigned i){return Column{m[0][i],m[1][i],m[3][i]};};
    const auto x=column(0), y=column(1), z=column(2), t=column(3);
    float scale=0,clip=0;
    for(unsigned i : {0u,1u,3u}) {
        float extent=0;
        for(unsigned j=0;j<3;++j) {
            const float term=std::fabs(m[i][j]);
            extent+=term*g.radius[j];
            scale=std::max(scale,term);
        }
        if(i==3 && !(t.w>extent*1.00001f)) return 0;
        clip=std::max(clip,extent+std::fabs(m[i][3]));
    }
    // Allow for RSX DP4 rounding at each vertex. After subtraction the
    // two independent edges have component errors <= 2*error per unit
    // length (each voxel edge is at least one unit). Bound all six signed
    // products, with additional margin for the PPU determinant itself.
    const float error=2.e-6f*clip;
    const float guard=48.f*error*(clip+scale+error)*(scale+2*error);
    const float slope=std::fabs(det(x,y,z));
    if(!std::isfinite(guard+slope+t.x+t.y+t.w)) return 0;
    unsigned mask=0;
    auto reject=[&](unsigned side,float area,unsigned axis) {
        const float bound=guard+g.radius[axis]*slope;
        if(cw) area=-area;
        if(area < -bound) mask|=1u<<side;
        if(area >  bound) mask|=2u<<side;
    };
    reject(0, det(t,y,z),0); // +X, -X
    reject(2, det(t,x,y),2); // +Z, -Z
    reject(4,-det(t,z,x),1); // -Y, +Y
    return mask;
}

inline bool select(gpu::mesh::Slices& out,const gpu::State& state,voxels::View view,
                   unsigned slot,unsigned revision,const gpu::mesh::Transform& transform) {
    // Splitting a small draw costs more FIFO traffic than it saves.
    if(!state.cullBack || view.count<256) return false;
    const auto& g=cached(slot,revision,view);
    if(g.start[6]!=view.count) return false;
    const unsigned mask=backfaces(g,transform,state.frontCW);
    if(!mask) return false;
    // At most three disjoint runs out of six. Preserve triangle order for
    // blended and equal-depth geometry, including mirrored models.
    out.size=0;
    for(unsigned i=0;i<6;) {
        if(mask&(1u<<i)) { ++i; continue; }
        const unsigned start=g.start[i];
        do { ++i; } while(i<6 && !(mask&(1u<<i)));
        out.spans[out.size++]={start*6,(g.start[i]-start)*6};
    }
    return true;
}

} // namespace barony::render::models::faces
