// g++ -std=c++17 -O2 -Wall -Wextra -Werror -I. platform/ps3/render_tests/voxel_faces.cpp
// Optional argument is the private content root with models/models.txt.
#include "../voxel_faces.hpp"
#include "src/engine/asset_io.hpp"
#include <cstdio>
#include <limits>
#include <string>

namespace {
using namespace barony;
namespace faces=render::models::faces;
using gpu::mesh::Slices;
using gpu::mesh::Transform;
#define CHECK(expr) do { if(!(expr)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#expr); std::abort(); } } while(0)
struct Model {
    int sizex=9,sizey=8,sizez=7;
    unsigned char* data=nullptr;
    unsigned char palette[256][3]{};
};

// Independent per-triangle reference. Project in shader order and check the
// signed area after division, including mirrors, blend and CW/CCW changes.
struct Point { double x,y; };
unsigned clippedFront=0,draws=0;
Point project(voxels::Vertex v,const Transform& t) {
    auto dot=[&](const float* m){return m[0]*v.x+m[1]*v.y+m[2]*v.z+m[3];};
    double w=dot(t.rows[3]);
    CHECK(w>0);
    return {dot(t.rows[0])/w,dot(t.rows[1])/w};
}
unsigned verify(voxels::View view,unsigned id,unsigned revision,const Transform& t,bool cw,bool blend) {
    gpu::State state{};
    state.cullBack=true;
    state.frontCW=cw;
    state.blend=blend;
    Slices list;
    if(!faces::select(list,state,view,id,revision,t)) { ++draws; return 0; }
    CHECK(list.valid(view.vertexCount()));
    draws+=list.size;
    unsigned skipped=0,r=0;
    for(unsigned i=0;i<view.vertexCount();i+=3) {
        if(r<list.size && list.spans[r].first==i) {
            i+=list.spans[r++].count-3;
            continue;
        }
        const Point a=project(view.vertex(i),t), b=project(view.vertex(i+1),t), c=project(view.vertex(i+2),t);
        double area=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
        if(!(cw ? area>0 : area<0)) {
            // Each triangle of any skipped front-facing quad must be
            // strictly outside the same homogeneous viewport plane.
            CHECK(std::min({a.x,b.x,c.x})>1 || std::max({a.x,b.x,c.x})< -1 ||
                  std::min({a.y,b.y,c.y})>1 || std::max({a.y,b.y,c.y})< -1);
            ++clippedFront;
        }
        ++skipped;
    }
    CHECK(r==list.size && skipped);
    return skipped;
}

Transform camera(unsigned i) {
    Transform t{};
    const float yaw=i*.765f,pitch=i*1.031f;
    const float x=std::cos(yaw), z=std::sin(yaw), y=std::cos(pitch), h=std::sin(pitch);
    const float mirror=(i&1) ? -1.f : 1.f;
    auto& m=t.rows;
    m[0][0]=mirror*x; m[0][2]=z; m[0][3]=float(int(i%39)-19);
    m[1][0]=-mirror*z*h; m[1][1]=y; m[1][2]=x*h; m[1][3]=float(int(i%17)-8);
    m[3][0]=-mirror*z*y; m[3][1]=-h; m[3][2]=x*y; m[3][3]=40.f+i%211;
    return t;
}

void verifySweeps(voxels::View view) {
    if(!view.count) return;
    const auto g=faces::partition(view);
    CHECK(g.start[6]==view.count);
    int16_t lo[3],hi[3];
    g.bounds(lo,hi);
    for(unsigned k=0;k<3;++k) {
        int16_t a=view.data[0].a[k],b=a;
        for(unsigned i=0;i<view.count;++i) {
            const auto& q=view.data[i];
            a=std::min(a,std::min(q.a[k],q.b[k]));
            b=std::max(b,std::max(q.a[k],q.b[k]));
        }
        CHECK(lo[k]==a && hi[k]==b);
    }
    for(unsigned side=0;side<6;++side) {
        for(unsigned i=g.start[side];i<g.start[side+1];++i) {
            CHECK(view.data[i].side==side);
            if(i>g.start[side]) CHECK(faces::plane(view.data[i-1],side)>=faces::plane(view.data[i],side));
        }
    }
}

void synthetic() {
    unsigned char data[9*8*7];
    Model v;
    v.data=data;
    for(unsigned i=0;i<sizeof(data);++i) data[i]=(i%4==0) ? 255 : i%3;
    for(unsigned i=0;i<3;++i) v.palette[i][i]=255;
    voxels::Builder b;
    CHECK(b.build(v));
    const auto view=b.view();
    CHECK(view.count>=256);
    verifySweeps(view);
    gpu::State state{};
    Slices list;
    auto t=camera(17);
    auto selected=[&](){return faces::select(list,state,view,1,1,t);};
    CHECK(!selected());
    state.cullBack=true;
    CHECK(selected() && list.valid(view.vertexCount()));
    list.spans[0].first+=3;
    CHECK(!list.valid(view.vertexCount()));
    list.spans[0]={0,~0u};
    CHECK(!list.valid(view.vertexCount()));
    t.rows[3][3]=0;
    CHECK(!selected());
    t=camera(17);
    t.rows[1][0]=std::numeric_limits<float>::quiet_NaN();
    CHECK(!selected());
    t={};
    t.rows[0][0]=t.rows[1][1]=t.rows[3][3]=1;
    CHECK(selected() && list.size==2); // orthographic, four edge-on sides
#if BARONY_PS3_VOXEL_PLANES
    // Long sightline with the camera between planes of the two X sweeps.
    // Check that some boundary falls within a sweep in both windings.
    t.rows[3][2]=-1;
    t.rows[3][3]=1024;
    const auto g=faces::partition(view);
    for(bool cw : {false,true}) {
        state.frontCW=cw;
        CHECK(selected() && verify(view,1,1,t,cw,true));
        bool trimmed=false;
        for(unsigned i=0;i<list.size;++i) {
            const auto span=list.spans[i];
            const auto edge=(cw ? span.first+span.count : span.first)/6;
            trimmed|=!std::binary_search(g.start,g.start+7,edge);
        }
        CHECK(trimmed);
    }
#endif
    unsigned skipped=0;
    for(unsigned i=0;i<2048;++i) {
        t=camera(i);
        if(i%3==0) t.rows[0][0]*=.015625f;
        skipped+=verify(view,(i&1)?1:513,1,t,i&2,i&4);
    }
    CHECK(skipped>2048*view.count/2);
    std::printf("PASS 2048 views, %u invisible triangles skipped of %u\n",skipped,4096*view.count);
    for(unsigned i=0;i<sizeof(data);++i) if(i%7==0) data[i]=255;
    CHECK(b.build(v) && b.view().count!=view.count);
    CHECK(verify(b.view(),1,2,camera(103),true,true));
}

void boundaries() {
    Slices spans;
    // Four interior gaps, keep the two largest even if the last one
    // replaces an earlier split. The other gaps are safe to resubmit.
    for(unsigned start:{0u,1800u,3000u,6000u,6600u})
        faces::append(spans,start,start+60);
    CHECK(spans.valid(6660) && spans.size==3);
    CHECK(spans.spans[0].first==0 && spans.spans[0].count==60);
    CHECK(spans.spans[1].first==1800 && spans.spans[1].count==1260);
    CHECK(spans.spans[2].first==6000 && spans.spans[2].count==660);
#if BARONY_PS3_VOXEL_PLANES
    faces::append(spans,6666,6672);
    CHECK(spans.valid(6672) && spans.size==3 && spans.spans[2].count==672);
#endif

    // Pan a large, asymmetric model across each edge. Unlike a face
    // reference based on normals, verify() projects every omitted triangle.
    unsigned char data[15*12*11];
    Model v{15,12,11,data,{}};
    for(unsigned i=0;i<sizeof(data);++i) data[i]=(i%5==0) ? 255 : i%3;
    for(unsigned i=0;i<3;++i) v.palette[i][i]=255;
    voxels::Builder b;
    CHECK(b.build(v) && b.view().count>=1024);
    const auto view=b.view();
    unsigned skipped=0;
    for(unsigned i=0;i<512;++i) {
        auto t=camera(i);
        t.rows[3][3]=32.f;
        t.rows[(i/2)%2][3]=((i&1)?1.f:-1.f)*(32.f+(int(i%31)-15)*.5f);
        skipped+=verify(view,2,3,t,i&4,i&8);
    }
    CHECK(skipped);
    CHECK(BARONY_PS3_VOXEL_PLANES ? clippedFront>0 : clippedFront==0);
    std::printf("PASS 512 edge views, %u invisible triangles including %u offscreen front faces\n",
        skipped,clippedFront);
}

struct File {
    std::FILE* f;
    ~File(){if(f) std::fclose(f);}
    std::size_t size(){
        std::fseek(f,0,SEEK_END);
        const auto size=std::ftell(f);
        std::rewind(f);
        return size;
    }
    std::size_t read(void* dst,std::size_t width,std::size_t n){return std::fread(dst,width,n,f);}
};
void installed(const std::string& root) {
    auto open=[&](const std::string& path){return std::fopen((root+"/"+path).c_str(),"rb");};
    File list{open("models/models.txt")};
    CHECK(list.f);
    char name[256];
    unsigned id=0,triangles=0,skipped=0;
    unsigned architecture=0,omitted=0,calls=0,instances=0;
    voxels::Builder b;
    while(std::fgets(name,sizeof(name),list.f)) {
        name[std::strcspn(name,"\r\n")]=0;
        CHECK(!std::strncmp(name,"models/",7) && !std::strstr(name,"..") && !std::strpbrk(name,":\\"));
        File file{open(std::string("themes/merry/")+name)};
        if(!file.f) file.f=open(name);
        CHECK(file.f);
        assets::Reader<File> reader(file);
        Model v;
        CHECK(assets::readSlab(reader,v) && b.build(v));
        std::free(v.data);
        verifySweeps(b.view());
        for(unsigned i=0;i<4;++i) {
            triangles+=b.view().count*2;
            skipped+=verify(b.view(),voxels::modelVao(id),1,camera(i*51+19),i&1,i&2);
        }
        // Keep the original mesh at every distance. Sample both the
        // middle of the frame and the edge across a full rotation.
        constexpr char prefix[]="models/decorations/Labyrinth_";
        if(!std::strncmp(name,prefix,sizeof(prefix)-1)) {
            const auto start=draws;
            for(unsigned i=0;i<48;++i) for(float distance:{128.f,256.f,512.f,768.f}) {
                Transform t{};
                const float yaw=i*3.14159265f/12.f;
                const float x=std::cos(yaw),z=std::sin(yaw);
                auto& m=t.rows;
                m[0][0]=x; m[0][2]=z; m[0][3]=(i>=24?distance:0.f)+float(int(i%19)-9);
                m[1][1]=1; m[1][3]=float(int(i%17)-8);
                m[3][0]=-z; m[3][2]=x; m[3][3]=distance;
                architecture+=b.view().count*2;
                omitted+=verify(b.view(),voxels::modelVao(id),1,t,true,i&1);
                ++instances;
            }
            calls+=draws-start;
        }
        ++id;
    }
    CHECK(!std::ferror(list.f) && id && skipped);
    std::printf("PASS %u model slots, 4 views, %u invisible triangles skipped of %u\n",id,skipped,triangles);
    if(instances) std::printf("PASS Labyrinth: %u instances, %u triangles submitted of %u in %u draws\n",
        instances,architecture-omitted,architecture,calls);
}
}
int main(int argc,char** argv) {
    synthetic();
    boundaries();
    if(argc==2) installed(argv[1]);
}
