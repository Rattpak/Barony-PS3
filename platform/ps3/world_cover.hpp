#pragma once
#include "gpu/gpu.hpp"
#include "roof_cover.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace barony::render::cover {
// Only the depth footprint matters here. Record large convex faces from
// actual successful world draws. Never infer a wall from the collision map.
struct Point { float x,y,z; };
struct Edge { float a,b,c; };
struct Face {
    Edge edge[4];
    float farZ, area;
};
struct Cover {
    static constexpr unsigned capacity=16;
    Face faces[capacity];
    gpu::Rect viewport{};
    unsigned size=0, smallest=0;
    bool recording=false;
    float minArea=.015f;
#if defined(BARONY_PS3_DEBUG_PROFILE)
    unsigned tests=0, hits=0, inputs=0;
#endif
    void reset(bool enable=false) {
        roof::layer.reset();
        recording=enable;
        size=smallest=0;
        minArea=.015f;
    }
    bool eligible(const gpu::State& s) const {
        const auto& v=s.viewport;
        return s.depthTest && s.nearDepth==0 && s.farDepth==1 &&
            v.w>=640 && v.h>=360 && (!size || !std::memcmp(&v,&viewport,sizeof v));
    }
    static bool same(const gpu::Vertex& a,const gpu::Vertex& b) {
        return a.x==b.x && a.y==b.y && a.z==b.z && a.w==b.w;
    }
    void record(const gpu::State& s,const gpu::Vertex* data,unsigned n) {
        if(!recording || !s.depthWrite || s.alphaTest || !eligible(s) ||
           (s.scissorEnabled && std::memcmp(&s.scissor,&s.viewport,sizeof viewport))) return;
        viewport=s.viewport;
        for(unsigned i=0;i+6<=n;i+=6) {
            const auto* q=data+i;
            // Cheap reject of distant, tiny and eye-crossing candidates.
            if(!(q->w>2 && q->w<320) || !same(q[0],q[3]) || !same(q[2],q[4])) continue;
            Point p[4];
            float farZ=-1;
            unsigned j=0;
            for(;j<4;++j) {
                const auto& v=q[j==3?5:j];
                if(!(v.w>2 && std::isfinite(v.w) && v.z>0 && v.z<v.w && std::fabs(v.x)<v.w*4 &&
                     std::fabs(v.y)<v.w*4)) break;
                const float inv=1.f/v.w;
                p[j]={v.x*inv,v.y*inv,v.z*inv};
                farZ=std::max(farZ,p[j].z);
            }
            if(j!=4) continue;
            const float sign=s.frontCW?-1.f:1.f;
            Face f{};
            for(j=0;j<4;++j) {
                const auto a=p[j], b=p[(j+1)&3], c=p[(j+2)&3];
                const float dx=sign*(b.x-a.x), dy=sign*(b.y-a.y);
                const float cross=dx*(c.y-a.y)-dy*(c.x-a.x);
                // Both triangles must face the camera and all four edges
                // must bound a strictly convex polygon. Ignore slivers.
                if(!(cross>.001f)) break;
                if(!(j&1)) f.area+=cross;
                f.edge[j]={-dy,dx,dy*a.x-dx*a.y};
            }
            if(j!=4 || f.area<minArea) continue;
            f.farZ=farZ;
            faces[size<capacity?size++:smallest]=f;
            if(size==capacity) {
                for(unsigned k=0;k<size;++k) if(faces[k].area<faces[smallest].area) smallest=k;
                minArea=faces[smallest].area;
            }
        }
    }
    // lo/hi are clip-space intervals. gap is a conservative lower bound
    // for Z-W, avoiding loss of precision for long views with Z close to W.
    bool obscured(const float* lo,const float* hi,float gap,float epsilon,unsigned count) {
        const float nearW=lo[3]-epsilon, farW=hi[3]+epsilon;
        if(!(nearW>4 && farW>=nearW && gap<0 && std::isfinite(farW) && epsilon>=0)) return false;
        const float nearZ=1.f+(gap-2*epsilon)/nearW;
        float low[2],high[2];
        const float a=1.f/nearW,b=1.f/farW;
        for(unsigned j=0;j<2;++j) {
            const float l=lo[j]-epsilon,h=hi[j]+epsilon;
            if(!(l<=h && std::isfinite(l) && std::isfinite(h))) return false;
            low[j]=std::max(-1.f,l*(l<0?a:b));
            high[j]=std::min(1.f,h*(h<0?b:a));
            if(low[j]>high[j]) return false;
        }
#if defined(BARONY_PS3_DEBUG_PROFILE)
        if(!count) ++tests;
#else
        (void)count;
#endif
        // Keep a full pixel of clearance on every edge and generous depth
        // slack. A different face cannot fill a gap in the tested face.
        const float mx=2.1f/viewport.w, my=2.1f/viewport.h;
        for(unsigned i=0;i<size;++i) {
            const auto& f=faces[i];
            if(!(f.farZ+.0001f<nearZ)) continue;
            unsigned j=0;
            for(;j<4;++j) {
                const auto& e=f.edge[j];
                const float x=e.a<0 ? high[0]+mx : low[0]-mx;
                const float y=e.b<0 ? high[1]+my : low[1]-my;
                if(!(e.a*x+e.b*y+e.c>.00001f)) break;
            }
            if(j==4) {
#if defined(BARONY_PS3_DEBUG_PROFILE)
                if(count) ++hits;
                inputs+=count;
#endif
                return true;
            }
        }
        return false;
    }
};
inline Cover world;
}
