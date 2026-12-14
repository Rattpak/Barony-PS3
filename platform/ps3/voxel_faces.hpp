#pragma once
#include "gpu/mesh.hpp"
#include "src/engine/voxel_mesh.hpp"
#include <cmath>

#ifndef BARONY_PS3_VOXEL_PLANES
#define BARONY_PS3_VOXEL_PLANES 1
#endif

namespace barony::render::models::faces {

inline int plane(const voxels::Quad& q,unsigned side) {
    constexpr unsigned axes[]={0,2,1};
    const int coord=q.a[axes[side/2]];
    return side==0 || side==2 || side==5 ? coord : -coord;
}

struct Groups {
    unsigned start[7];
    float radius[3];
    int16_t outer[6],inner[6];
    // Normals in render space are +X, -X, +Z, -Z, -Y and +Y.
    // Outer distances describe the exact box in half-voxel units.
    void bounds(int16_t (&lo)[3],int16_t (&hi)[3]) const {
        lo[0]=-outer[1]; lo[1]=-outer[4]; lo[2]=-outer[3];
        hi[0]= outer[0]; hi[1]= outer[5]; hi[2]= outer[2];
    }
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
    for(unsigned i=0;i<6;++i) {
        g.outer[i]=plane(view.data[g.start[i]],i);
        g.inner[i]=plane(view.data[g.start[i+1]-1],i);
    }
    constexpr unsigned axes[]={0,2,1};
    for(unsigned i=0;i<3;++i) {
        const unsigned axis=axes[i];
        const int a=g.outer[2*i], b=g.outer[2*i+1];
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

struct Planes {
    float area[3], slope, guard[3];
    float clip=0;
    unsigned partial=0;

    bool hidden(unsigned side,int coord) const {
        const float base=(side&1) ? -area[side/2] : area[side/2];
        return base+slope*coord < -guard[side/2];
    }

    // Each sweep is ordered by decreasing distance along its normal.
    // When the eye is between planes, at most one end is back-facing.
    void trim(voxels::View view,unsigned side,unsigned& begin,unsigned& end) const {
        const bool prefix=slope<0;
        if(!(partial & (1u<<side))) return;
        const auto* cut=std::partition_point(view.data+begin,view.data+end,
            [&](const voxels::Quad& q){return hidden(side,plane(q,side))==prefix;});
        (prefix ? begin : end)=unsigned(cut-view.data);
    }
};

// A plane of quads has one fixed coordinate. For each viewport edge,
// maximize W +/- X or W +/- Y over the other two coordinates of the
// model's box. If the maximum is negative, all faces at that coordinate
// are offscreen, independent of winding or how the face is triangulated.
struct Window {
    float low[3],high[3];

    unsigned restrictTo(const Groups& g,const gpu::mesh::Transform& t,float clip) {
        int16_t lo[3],hi[3];
        g.bounds(lo,hi);
        unsigned mask=0;
        for(unsigned i=0;i<3;++i) { low[i]=lo[i]; high[i]=hi[i]; }
        const auto& m=t.rows;
        for(unsigned k=0;k<2;++k) for(float sign : {-1.f,1.f}) {
            // Keep a margin for RSX DP4, the PPU support calculation
            // and the boundary division. Coordinates are half voxels.
            float support=m[3][3]+sign*m[k][3]+(1.e-5f*clip+.125f);
            float a[3];
            for(unsigned i=0;i<3;++i) {
                a[i]=.5f*(m[3][i]+sign*m[k][i]);
                support+=a[i]*(a[i]<0 ? lo[i] : hi[i]);
            }
            if(!(support>0)) continue; // full model clipping is handled upstream
            for(unsigned i=0;i<3;++i) {
                if(!(support<std::fabs(a[i])*(hi[i]-lo[i]))) continue;
                if(a[i]>0) low[i]=std::max(low[i],hi[i]-support/a[i]);
                else high[i]=std::min(high[i],lo[i]-support/a[i]);
                constexpr unsigned sides[]={0,4,2};
                mask|=3u<<sides[i];
            }
        }
        return mask;
    }

    void trim(voxels::View view,const Groups& g,unsigned side,unsigned& begin,unsigned& end) const {
        constexpr unsigned axes[]={0,2,1};
        const unsigned axis=axes[side/2];
        const bool positive=side==0 || side==2 || side==5;
        const float first=positive ? high[axis] : -low[axis];
        const float last=positive ? low[axis] : -high[axis];
        if(g.outer[side]>first)
            begin=unsigned(std::partition_point(view.data+begin,view.data+end,
                [&](const voxels::Quad& q){return plane(q,side)>first;})-view.data);
        if(g.inner[side]<last)
            end=unsigned(std::partition_point(view.data+begin,view.data+end,
                [&](const voxels::Quad& q){return plane(q,side)>=last;})-view.data);
    }
};

// Keep at most the two largest worthwhile gaps. If a fourth run would be needed,
// submit the smallest hidden gap again instead of spending another draw.
// All surviving faces retain their original indices and order.
inline void append(gpu::mesh::Slices& out,unsigned begin,unsigned end) {
    auto* s=out.spans;
    auto gap=[&](unsigned i){return s[i+1].first-(s[i].first+s[i].count);};
    if(out.size) {
        auto& last=s[out.size-1];
        const unsigned skip=begin-(last.first+last.count);
        // Do not issue another indexed draw to skip a few isolated faces.
        constexpr unsigned minGap=BARONY_PS3_VOXEL_PLANES ? 32*6 : 1;
        if(skip<minGap || (out.size==3 && skip<=std::min(gap(0),gap(1)))) {
            last.count=end-last.first;
            return;
        }
        if(out.size==3) {
            const unsigned i=gap(0)<gap(1) ? 0 : 1;
            s[i].count=s[i+1].first+s[i+1].count-s[i].first;
            if(!i) s[1]=s[2];
            --out.size;
        }
    }
    s[out.size++]={begin,end-begin};
}

// Signed projected area, before dividing by the three positive W values.
// For an X-normal face the determinant per unit area is
// det(T,Y,Z) + planeX * det(X,Y,Z), with cyclic permutations for Y and Z.
// Bound the plane term for the whole axis. Keep both sides near tangency,
// on a non-finite transform or if any part could cross the eye.
inline unsigned backfaces(const Groups& g,const gpu::mesh::Transform& transform,bool cw,Planes& planes) {
    const auto& m=transform.rows;
    const auto column=[&](unsigned i){return Column{m[0][i],m[1][i],m[3][i]};};
    const auto x=column(0), y=column(1), z=column(2), t=column(3);
    float c[4]{},d[4]{},minW=0;
    for(unsigned i : {0u,1u,3u}) {
        float extent=0;
        for(unsigned j=0;j<3;++j) {
            const float term=std::fabs(m[i][j]);
            extent+=term*g.radius[j];
            d[i]=std::max(d[i],term);
        }
        if(i==3) {
            if(!(t.w>extent*1.00001f)) return 0;
            minW=t.w-extent;
        }
        c[i]=extent+std::fabs(m[i][3]);
    }
    const float lateral=std::max(c[0],c[1]),clip=std::max(lateral,c[3]);
    constexpr float e=2.e-6f;
#if BARONY_PS3_VOXEL_PLANES
    // At either triangle's right angle the normalized determinant is
    // det(A,U,V). A is a clip position and U,V are two different model
    // axes. In row i a DP4 can perturb A by e*c[i], or an edge by 2*e*c[i]
    // after subtracting endpoints and dividing by its length (at least 1).
    // Keep the X,Y,W bounds separate. A distant W cannot occur twice
    // in the same product, nor can the axis normal to the face be an edge.
    for(unsigned i : {0u,1u,3u}) d[i]+=2*e*c[i];
    const float xy=c[0]*c[1],xw=c[0]*c[3],yw=c[1]*c[3];
    const auto edge=[&](Column a) {
        return yw*std::fabs(a.x)+xw*std::fabs(a.y)+xy*std::fabs(a.w);
    };
    const float ex=edge(x),ey=edge(y),ez=edge(z);
    // Summing the six products gives at most 2*e*corner from A and
    // 4*e*(edge(U)+edge(V)+12*e*X*Y*W) from both edges together.
    // Double the edge allowance and reserve 16*e*corner for the vertex,
    // PPU determinant, slope times the endpoint and bound arithmetic.
    const float corner=c[0]*d[1]*d[3]+c[1]*d[0]*d[3]+c[3]*d[0]*d[1];
    const float padding=2*corner+12*e*xy*c[3];
    planes.guard[0]=8*e*(padding+ey+ez); // X sweep
    planes.guard[1]=8*e*(padding+ex+ey); // Z sweep
    planes.guard[2]=8*e*(padding+ez+ex); // Y sweep
#else
    const float scale=std::max({d[0],d[1],d[3]}),error=e*clip;
    for(auto& guard:planes.guard) guard=48.f*error*(clip+scale+error)*(scale+2*error);
#endif
    const float signedSlope=det(x,y,z);
    const float slope=std::fabs(signedSlope);
    if(!std::isfinite(planes.guard[0]+planes.guard[1]+planes.guard[2]+slope+clip)) return 0;
    if(minW<lateral) planes.clip=clip;
    // Plane coordinates are stored in half-voxel units.
    planes.slope=cw ? -.5f*signedSlope : .5f*signedSlope;
    unsigned mask=0;
    auto reject=[&](unsigned side,float area,unsigned axis) {
        const float bound=planes.guard[side/2]+g.radius[axis]*slope;
        if(cw) area=-area;
        planes.area[side/2]=area;
        if(area < -bound) mask|=1u<<side;
        else if(area > bound) mask|=2u<<side;
#if BARONY_PS3_VOXEL_PLANES
        else {
            // The two sweeps of a concave or off-center object can
            // occupy very different intervals along the same axis.
            for(unsigned i=side;i<side+2;++i) {
                const bool a=planes.hidden(i,g.outer[i]), b=planes.hidden(i,g.inner[i]);
                if(a && b) mask|=1u<<i;
                else if(a || b) planes.partial|=1u<<i;
            }
        }
#endif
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
    Planes planes;
    const unsigned mask=backfaces(g,transform,state.frontCW,planes);
    Window window;
    const unsigned clipped=BARONY_PS3_VOXEL_PLANES && view.count>=1024 && planes.clip>0 ?
        window.restrictTo(g,transform,planes.clip) : 0;
    const unsigned partial=planes.partial|clipped;
    if(!mask && !partial) return false;
    out.size=0;
    for(unsigned i=0;i<6;) {
        if(mask&(1u<<i)) { ++i; continue; }
        const unsigned first=i;
        ++i;
        if(!(partial&(1u<<first)))
            while(i<6 && !((mask|partial)&(1u<<i))) ++i;
        unsigned begin=g.start[first],end=g.start[i];
#if BARONY_PS3_VOXEL_PLANES
        planes.trim(view,first,begin,end);
        if(clipped&(1u<<first)) window.trim(view,g,first,begin,end);
#endif
        if(begin<end) append(out,begin*6,end*6);
    }
    return out.size && (out.size>1 || out.spans[0].count!=view.vertexCount());
}

} // namespace barony::render::models::faces
