// g++ -I. -std=c++17 -O2 -Wall -Wextra -Werror platform/ps3/render_tests/roof_models.cpp
#include "../roof_models.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using namespace barony;
using namespace barony::render::roof;
using gpu::mesh::Slices;
using Matrix=std::array<float,16>;
constexpr unsigned stride=Blocks::stride;
const unsigned slot=voxels::modelVao(1217);
unsigned rays=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)

gpu::State state() {
    gpu::State s;
    s.depthTest=true;
    s.viewport={0,0,1920,1080};
    return s;
}
Matrix model(float yaw=0,float scale=1) {
    const float c=std::cos(yaw)*scale,s=std::sin(yaw)*scale;
    return {c,0,s,0, 0,1,0,0, -s,0,c,0, 11.5f*32,47,5.5f*32,1};
}
struct P { double x,y,z; };
P sub(P a,P b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
P cross(P a,P b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
double dot(P a,P b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
P transform(voxels::Vertex v,const Matrix& m) {
    const auto at=[&](unsigned k) {
        return double(v.x)*m[k]+double(v.y)*m[k+4]+double(v.z)*m[k+8]+m[k+12];
    };
    return {at(0),at(1),at(2)};
}
struct Scene {
    std::vector<float> vertices;
    void quad(P a,P b,P c,P d) {
        for(auto p:{a,b,c,a,c,d})
            vertices.insert(vertices.end(),{float(p.x),float(p.y),float(p.z)});
    }
    void ceiling(unsigned end) {
        for(double x=0;x<32*end;x+=32) for(double z=96;z<288;z+=32)
            quad({x,16,z},{x+32,16,z},{x+32,16,z+32},{x,16,z+32});
    }
    void wall(bool gap) {
        for(double z=0;z<384;z+=32) for(double y:{-16.,16.}) {
            if(gap && z==160) continue;
            quad({192,y,z},{192,y,z+32},{192,y+32,z+32},{192,y+32,z});
        }
    }
    void submit(unsigned version,float x=1.5f,float y=1,float z=5.5f) const {
        layer.begin(16,12,x,y,z);
        layer.record(state(),reinterpret_cast<const unsigned char*>(vertices.data()),
                     unsigned(vertices.size()/3),version,7);
        layer.finish();
        CHECK(layer.ready);
    }
    // Direct double precision ray/triangle intersections against the
    // submitted front-facing geometry, independent of the inferred grid.
    bool hit(P target) const {
        const P eye{layer.x*32,layer.y,layer.z*32},dir=sub(target,eye);
        const auto point=[&](unsigned i){return P{vertices[i],vertices[i+1],vertices[i+2]};};
        for(unsigned i=0;i<vertices.size();i+=9) {
            const P a=point(i),u=sub(point(i+3),a),v=sub(point(i+6),a);
            const P h=cross(dir,v),s=sub(eye,a),q=cross(s,u);
            const double det=dot(u,h);
            if(det<=0) continue;
            const double b=dot(s,h)/det,c=dot(dir,q)/det,t=dot(v,q)/det;
            if(b>=-1.e-10 && c>=-1.e-10 && b+c<=1+1.e-10 && t>0 && t<1) return true;
        }
        return false;
    }
};

Slices full(voxels::View v) { return {{{0,v.vertexCount()}},1}; }
bool contains(const Slices& s,unsigned pos) {
    for(unsigned j=0;j<s.size;++j) if(pos-s.spans[j].first<s.spans[j].count) return true;
    return false;
}
void verify(const Scene& scene,voxels::View v,const Matrix& m,uint64_t mask,const Slices& source,
            bool exact=false) {
    Slices result;
    trim(result,source,mask);
    CHECK(source.valid(v.vertexCount()));
    CHECK(!result.size || result.valid(v.vertexCount())); // ordered, aligned and disjoint
    for(unsigned i=0;i<v.count;++i) {
        const bool input=contains(source,i*6),kept=contains(result,i*6);
        const bool hidden=(mask>>(i/stride))&1;
        if(exact) CHECK(kept==(input && !hidden));
        if(input && !hidden) CHECK(kept);
        // Even a hidden group resubmitted to keep the three-span limit
        // must pass the independent visibility test.
        if(!hidden) continue;
        P center{};
        for(unsigned j:{0u,1u,2u,4u}) {
            const auto p=transform(v.vertex(i*6+j),m);
            CHECK(scene.hit(p));
            center.x+=p.x/4; center.y+=p.y/4; center.z+=p.z/4;
        }
        CHECK(scene.hit(center));
        rays+=5;
    }
}

void masks() {
    // Alternating high and low surfaces with a partial final block.
    std::vector<voxels::Quad> q(5*stride+13);
    for(unsigned i=0;i<q.size();++i) {
        const short y=(i/stride)%2 ? -54 : -4;
        const short x=short(int(i%16)*2-16),z=short(int(i/16%8)*2-8);
        q[i]={{x,y,z},{short(x+2),y,short(z+2)},1,2,3,4};
    }
    const voxels::View v{q.data(),unsigned(q.size())};
    auto s=state();
    auto m=model();
    auto mask=[&](){return hiddenBlocks(s,v,slot,1,m.data());};
    Scene ceiling;
    ceiling.ceiling(7);
    ceiling.submit(1);
    const unsigned generation=layer.generation;
    CHECK(mask()==0x15);
    verify(ceiling,v,m,mask(),full(v),true);
    const Slices partial={{{6*19,6*(2*stride-22)}, {6*(2*stride+9),6*(2*stride-11)},
                           {6*(4*stride+7),6*(stride+6)}},3};
    verify(ceiling,v,m,mask(),partial,true);
    ceiling.submit(1);
    CHECK(layer.generation==generation && mask()==0x15);
    ceiling.submit(1,4.5f);
    CHECK(layer.generation!=generation && !mask());
    ceiling.submit(1);
    CHECK(mask()==0x15);
    m[5]=-1;
    CHECK(!mask());
    m=model();
    m[3]=.1f;
    CHECK(!mask());
    m=model();
    s.depthTest=false;
    CHECK(!mask());
    s=state();
    s.viewport.x=1;
    CHECK(!mask());
    s=state();
    CHECK(!hiddenBlocks(s,v,voxels::modelVao(1216),1,m.data()));
    CHECK(!hiddenBlocks(s,{q.data(),Blocks::limit*stride+1},slot,1,m.data()));
    Scene wall,door;
    wall.wall(false);
    door.wall(true);
    wall.submit(2);
    CHECK(mask()==0x3f);
    verify(wall,v,m,mask(),full(v),true);
    door.submit(3);
    CHECK(!mask());
    ceiling.submit(4);
    CHECK(mask()==0x15);
    for(auto& face:q) face.a[1]=face.b[1]=-54;
    CHECK(!hiddenBlocks(s,v,slot,2,m.data())); // new mesh revision
    layer.reset();
    CHECK(!hiddenBlocks(s,v,slot,3,m.data()));
}

void arches() {
    // Use the actual mesh builder and its six sweeps. Change orientation,
    // handedness, pitch and scale while reusing the same instance slot.
    struct Model {
        int sizex=32,sizey=32,sizez=64;
        unsigned char* data;
        unsigned char palette[256][3]{{20,40,60},{30,50,70}};
    };
    std::vector<unsigned char> data(32*32*64,255);
    Model arch;
    arch.data=data.data();
    for(unsigned x=0;x<32;++x) for(unsigned z=0;z<32;++z)
        for(unsigned y=32;y<63-std::min(27u,x);++y) data[(x*32+z)*64+y]=(x+z+y)%2;
    voxels::Builder builder;
    CHECK(builder.build(arch));
    const auto v=builder.view();
    CHECK(v.count>5*stride && v.count<=Blocks::limit*stride);
    Scene scene;
    scene.ceiling(7);
    unsigned partial=0;
    for(unsigned i=0;i<32;++i) {
        scene.submit(5,1.5f+(i%4)*.25f,float(int(i%9)-4),5.5f);
        auto m=model(i*.39269908f,(i&1 ? -.75f : 1.f));
        if(i%3==0) for(unsigned k:{0u,4u,8u}) {
            const float y=m[k+1],z=m[k+2],c=std::cos(.06f),s=std::sin(.06f);
            m[k+1]=c*y-s*z;
            m[k+2]=s*y+c*z;
        }
        const auto bits=hiddenBlocks(state(),v,slot,4,m.data());
        verify(scene,v,m,bits,full(v));
        const unsigned blocks=1+(v.count-1)/stride;
        if(bits && bits!=(~uint64_t(0)>>(64-blocks))) ++partial;
    }
    CHECK(partial && rays>100000);
    std::printf("PASS roof models: %u independently blocked rays\n",rays);
}
}
static void runs() {
    uint64_t seed=0x58b8a0a773366311ull;
    auto next=[&](){ seed^=seed<<13; seed^=seed>>7; seed^=seed<<17; return seed; };
    constexpr unsigned unit=Blocks::stride*6;
    for(unsigned k=0;k<20000;++k) {
        Slices in{},ref{},out{};
        const uint64_t hidden=k%19 ? next() : (k%2 ? UINT64_MAX : 0);
        for(unsigned n=0;n<3;++n) {
            const unsigned start=unit*(n*20)+6*(next()%stride);
            const unsigned stop=(n==2 ? 64 : (n+1)*20)*unit-6*(next()%stride);
            in.spans[in.size++]={start,stop-start};
            for(unsigned pos=start;pos<stop;) {
                const unsigned j=pos/unit;
                const unsigned end=std::min(stop,(j+1)*unit);
                if(!(hidden&(uint64_t(1)<<j))) barony::render::models::faces::append(ref,pos,end);
                pos=end;
            }
        }
        trim(out,in,hidden);
        CHECK(ref.size==out.size && !std::memcmp(ref.spans,out.spans,ref.size*sizeof(ref.spans[0])));
    }
}
int main() { masks(); arches(); runs(); }
