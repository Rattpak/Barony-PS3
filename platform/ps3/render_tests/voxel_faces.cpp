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
    if(!faces::select(list,state,view,id,revision,t)) return 0;
    CHECK(list.valid(view.vertexCount()));
    unsigned skipped=0,r=0;
    for(unsigned i=0;i<view.vertexCount();i+=3) {
        if(r<list.size && list.spans[r].first==i) {
            i+=list.spans[r++].count-3;
            continue;
        }
        const Point a=project(view.vertex(i),t), b=project(view.vertex(i+1),t), c=project(view.vertex(i+2),t);
        double area=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
        CHECK(cw ? area>0 : area<0);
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
    unsigned skipped=0;
    for(unsigned i=0;i<2048;++i) {
        t=camera(i);
        if(i%3==0) t.rows[0][0]*=.015625f;
        skipped+=verify(view,(i&1)?1:513,1,t,i&2,i&4);
    }
    CHECK(skipped>2048*view.count/2);
    std::printf("PASS 2048 views, %u back-facing triangles skipped of %u\n",skipped,4096*view.count);
    for(unsigned i=0;i<sizeof(data);++i) if(i%7==0) data[i]=255;
    CHECK(b.build(v) && b.view().count!=view.count);
    CHECK(verify(b.view(),1,2,camera(103),true,true));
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
        for(unsigned i=0;i<4;++i) {
            triangles+=b.view().count*2;
            skipped+=verify(b.view(),voxels::modelVao(id),1,camera(i*51+19),i&1,i&2);
        }
        ++id;
    }
    CHECK(!std::ferror(list.f) && id && skipped);
    std::printf("PASS %u model slots, 4 views, %u back-facing triangles skipped of %u\n",id,skipped,triangles);
}
}
int main(int argc,char** argv) {
    synthetic();
    if(argc==2) installed(argv[1]);
}
