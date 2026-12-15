// g++ -std=c++17 -O2 -Wall -Wextra -Werror platform/ps3/render_tests/world_cover.cpp
#include "../world_cover.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>

namespace {
using namespace barony;
using render::cover::Cover;
using V=gpu::Vertex;
using Quad=std::array<V,6>;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)
V vertex(float x,float y,float z=.4f,float w=10) {
    return {x*w,y*w,z*w,w,0,0,1,1,1,1};
}
gpu::State state() {
    gpu::State s;
    s.viewport={0,0,1280,720};
    s.depthTest=s.cullBack=true;
    return s;
}
struct P { double x,y,z; };
P project(V v) { return {double(v.x)/v.w,double(v.y)/v.w,double(v.z)/v.w}; }
double orient(P a,P b,P c) {
    return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
}
// Independent double-precision triangle coverage and interpolated NDC depth.
bool covers(const V* t,bool cw,P p) {
    const P a=project(t[0]),b=project(t[1]),c=project(t[2]);
    const double area=orient(a,b,c);
    if(cw ? area>=0 : area<=0) return false;
    const double u=orient(b,c,p)/area,v=orient(c,a,p)/area,w=orient(a,b,p)/area;
    return std::min({u,v,w})>=-1e-12 && u*a.z+v*b.z+w*c.z<p.z;
}
void edges() {
    auto s=state();
    const auto a=vertex(-.8f,-.8f),b=vertex(0,-.8f),c=vertex(0,0),d=vertex(-.8f,0);
    const Quad q={a,b,c,a,c,d};
    Cover cover{};
    auto record=[&](const gpu::State& st,const Quad& face,unsigned n=6) {
        cover.record(st,face.data(),n);
    };
    record(s,q);
    CHECK(!cover.size);
    cover.reset(true);
    for(unsigned i=0;i<8;++i) {
        auto bad=s;
        switch(i) {
            case 0: bad.depthTest=false; break;
            case 1: bad.depthWrite=false; break;
            case 2: bad.alphaTest=true; break;
            case 3: bad.nearDepth=.5f; break;
            case 4: bad.farDepth=.5f; break;
            case 5: bad.scissorEnabled=true; break;
            case 6: bad.viewport.w=320; break;
            case 7: bad.frontCW=true; break;
        }
        record(bad,q);
        CHECK(!cover.size);
    }
    record(s,q,5);
    record(s,{a,b,c,b,c,d});
    record(s,{a,b,c,a,b,d});
    record(s,{a,c,b,a,b,d});
    record(s,{a,b,c,a,c,vertex(-.5f,-.6f)});
    auto infinite=q;
    infinite[2].w=infinite[4].w=std::numeric_limits<float>::infinity();
    record(s,infinite);
    for(float w:{-1.f,0.f,2.f,std::numeric_limits<float>::quiet_NaN()}) {
        auto bad=q;
        bad[5].w=w;
        record(s,bad);
    }
    CHECK(!cover.size);
    record(s,q);
    CHECK(cover.size==1 && cover.eligible(s));
    auto shifted=s;
    ++shifted.viewport.y;
    CHECK(!cover.eligible(shifted));
    record(shifted,q);
    CHECK(cover.size==1);
    float lo[]={-6,-6,8,10},hi[]={-2,-2,8,10};
    auto hidden=[&](float gap){ return cover.obscured(lo,hi,gap,.0001f,3000); };
    CHECK(hidden(-2));
    CHECK(!hidden(-6) && !hidden(-5.9999f) && !hidden(-7));
    CHECK(!hidden(std::numeric_limits<float>::quiet_NaN()));
    hi[0]=-.001f;
    CHECK(!hidden(-2)); // less than one pixel from the edge
    hi[0]=-2;
    lo[3]=4;
    CHECK(!hidden(-2));
    lo[3]=10;
    for(unsigned i=0;i<100;++i) record(s,q);
    CHECK(cover.size==Cover::capacity && hidden(-2));
    cover.reset();
    CHECK(!cover.size && !hidden(-2));
    float vp[16]={1};
    const auto draw=[&](bool scan) {
        cover.reset(); // depth clear before each new camera pass
        cover.reset(true,vp);
        CHECK(cover.recording && cover.scan==scan);
        record(s,q);
        CHECK(cover.size==unsigned(scan));
    };
    draw(true);
    CHECK(cover.obscured(lo,hi,-2,.0001f,0)); // first bound only
    for(unsigned i=0;i<7;++i) {
        draw(false);
        CHECK(!hidden(-2));
    }
    draw(true);
    CHECK(hidden(-2));
    draw(true);
    draw(false);
    vp[15]=1;
    for(unsigned i=0;i<6;++i) {
        ++vp[12];
        draw(false);
        CHECK(!hidden(-2));
    }
    draw(true);
    for (unsigned delay : {16u,32u,32u}) {
        for(unsigned i=1;i<delay;++i) draw(false);
        draw(true);
    }
    CHECK(hidden(-2));
    draw(true);
    for(unsigned i=1;i<8;++i) draw(false);
    draw(true);
    cover.reset(true);
    record(s,q);
    CHECK(hidden(-2));
}
void replacement() {
    const auto s=state();
    Cover cover{};
    cover.reset(true);
    auto fill=[&](float x,float y,float h) {
        const auto a=vertex(x-h,y-h),b=vertex(x+h,y-h),c=vertex(x+h,y+h),d=vertex(x-h,y+h);
        const Quad q={a,b,c,a,c,d};
        for(unsigned i=0;i<Cover::capacity;++i) cover.record(s,q.data(),6);
        CHECK(cover.size==Cover::capacity);
    };
    auto hides=[&](float x,float y) {
        const float lo[]={10*x-.2f,10*y-.2f,8,10},hi[]={10*x+.2f,10*y+.2f,8,10};
        return cover.obscured(lo,hi,-2,.0001f,3000);
    };
    fill(-.5f,-.5f,.2f);
    CHECK(hides(-.5f,-.5f) && !hides(.5f,.5f));
    fill(.5f,.5f,.25f);
    CHECK(!hides(-.5f,-.5f) && hides(.5f,.5f));
    fill(-2.f,0,.3f); // Retain the original area ranking, skip every edge test.
    CHECK(!(cover.xMask[0] | cover.xMask[1] | cover.yMask[0] | cover.yMask[1]));
    fill(0,0,.4f);
    CHECK(hides(0,0));
    cover.reset(true);
    CHECK(!hides(0,0));
}
void randomized() {
    std::mt19937 rng(0x577d97u);
    std::uniform_real_distribution<float> unit(0,1);
    auto r=[&](){return unit(rng);};
    unsigned hits=0,cwHits=0,points=0;
    for(unsigned i=0;i<100000;++i) {
        auto s=state();
        s.frontCW=i&1;
        const float cx=2*r()-1,cy=2*r()-1,h=.1f+r(),k=.1f+r(),angle=6.28f*r();
        const float u=std::cos(angle),v=std::sin(angle);
        auto corner=[&](float x,float y) {
            if(s.frontCW) x=-x;
            return vertex(cx+u*x-v*y,cy+v*x+u*y,.1f+.65f*r(),4+200*r());
        };
        const V a=corner(-h,-k),b=corner(h,-k),c=corner(h,k),d=corner(-h,k);
        const Quad q={a,b,c,a,c,d};
        Cover cover{};
        cover.reset(true);
        cover.record(s,q.data(),6);
        const float w=5+200*r(),w2=w*(1+.3f*r()),gap=-w*(.01f+.8f*r());
        const float x=(cx+r()-.5f)*w,y=(cy+r()-.5f)*w,ex=r()*w*.25f,ey=r()*w*.25f;
        float lo[]={x-ex,y-ey,w+gap,w},hi[]={x+ex,y+ey,w2+gap,w2};
        const bool hidden=cover.obscured(lo,hi,gap,1e-5f*w,4096);
        // Bypass only the broad phase and compare each decision, including
        // wall bounds crossing an axis or extending beyond the viewport.
        const unsigned mask=cover.size ? 0x80000000u : 0;
        cover.xMask[0]=cover.xMask[1]=cover.yMask[0]=cover.yMask[1]=mask;
        CHECK(cover.obscured(lo,hi,gap,1e-5f*w,4096)==hidden);
        if(!hidden) continue;
        ++hits;
        cwHits+=s.frontCW;
        for(double z:{double(w),double(w2)}) {
            const double left=std::max(-1.,lo[0]/z),right=std::min(1.,hi[0]/z);
            const double bottom=std::max(-1.,lo[1]/z),top=std::min(1.,hi[1]/z);
            if(left>right || bottom>top) continue;
            for(double px:{left,(left+right)*.5,right}) for(double py:{bottom,(bottom+top)*.5,top}) {
                const P p{px,py,1.+gap/z};
                CHECK(covers(q.data(),s.frontCW,p) || covers(q.data()+3,s.frontCW,p));
                ++points;
            }
        }
    }
    CHECK(hits>5000 && cwHits>2000 && hits-cwHits>2000 && points>50000);
    std::printf("PASS 100000 world covers: %u rejected, %u CW, %u coverage/depth checks\n",hits,cwHits,points);
}
}
int main() { edges(); replacement(); randomized(); }
