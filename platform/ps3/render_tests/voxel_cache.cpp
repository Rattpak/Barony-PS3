// g++ -std=c++17 -O2 -I. -I/opt/ps3dev/portlibs/ppu/include/SDL2 -DBARONY_PS3_DEBUG_PROFILE platform/ps3/render_tests/voxel_cache.cpp
#include "../voxel_draw.hpp"
#include <cstdio>

namespace {
using namespace barony;
using namespace render;
using namespace models;
using gpu::mesh::Result;
using gpu::mesh::Slices;
using gpu::mesh::Source;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)
gpu::mesh::Transform submitted;
Slices visible;
unsigned submissions;
Result requested=Result::Drawn;
}

namespace barony::render { Context ctx; }
namespace barony::gpu {
uint32_t upload(int,int,const uint8_t*,size_t) { return 0; }
mesh::Result mesh::draw(const State&,const Source& source,const Transform& matrix,bool) {
    ++submissions;
    submitted=matrix;
    visible=source.visible ? *source.visible : Slices{};
    return requested;
}
}

int main() {
    State s;
    s.depthTest=s.cullBack=true;
    s.viewport={0,0,1920,1080};
    Program p;
    auto* u=p.u;
    u[MapDims][0]=16; u[MapDims][1]=12;
    auto& model=u[Model];
    model[12]=11.5f*32; model[13]=47; model[14]=5.5f*32;
    auto mvp=u[View];
    mvp[15]=128;
    ctx.array=voxels::modelVao(1219);
    Source key{ctx.array,42,2048*6,nullptr,nullptr,nullptr,true};
    scenery::Entry item{};
    auto repeat=[&](){return item.prepare(key,s,u,mvp);};
    CHECK(!repeat() && repeat());
    for(unsigned i=0;i<16;++i) {
        mvp[i]+=.125f;
        CHECK(!repeat() && repeat());
        model[i]-=.25f;
        CHECK(!repeat() && repeat());
        model[i]+=.25f; mvp[i]-=.125f;
        CHECK(!repeat());
    }
    ++key.revision; CHECK(!repeat());
    ++key.slot; CHECK(!repeat());
    ++key.count; CHECK(!repeat());
    ++s.viewport.x; CHECK(!repeat());
    --s.viewport.x; CHECK(!repeat());
    s.frontCW=true; CHECK(!repeat());
    ++roof::layer.generation; CHECK(!repeat());
    u[MapDims][1]=14; CHECK(!repeat());
    u[MapDims][1]=12; CHECK(!repeat());
    CHECK(scenery::lookup(key,s,true,model));
    CHECK(!scenery::lookup(key,s,false,model));
    key.unitAlpha=false; CHECK(!scenery::lookup(key,s,true,model));
    key.unitAlpha=true;
    s.cullBack=false; CHECK(!scenery::lookup(key,s,true,model));
    s.cullBack=true; s.depthTest=false; CHECK(!scenery::lookup(key,s,true,model));
    s.depthTest=true; s.farDepth=.99f; CHECK(!scenery::lookup(key,s,true,model));
    s.farDepth=1;

    // A 12 by 12 room with a pillar every fourth cell fits in the cache,
    // including cells that used to collide in the direct-mapped table.
    const auto room=[&](unsigned first) {
        auto source=key;
        auto pose=model;
        const auto visit=[&](unsigned i) {
            source.slot=i<144 ? 1218 : 1215;
            const unsigned j=i<144 ? i : (i-144)*4;
            pose[12]=16+32*(first+j/12);
            pose[14]=16+32*(first+j%12);
            return scenery::lookup(source,s,true,pose);
        };
        scenery::Entry* saved[180];
        for(unsigned i=0;i<180;++i) {
            saved[i]=visit(i);
            CHECK(saved[i]);
            for(unsigned j=0;j<i;++j) CHECK(saved[i]!=saved[j]);
        }
        for(unsigned i=0;i<180;++i) CHECK(visit(i)==saved[i]);
    };
    for(unsigned i=0;i<4;++i) room(1+i*13);
    room(1);

    struct Model {
        int sizex=10,sizey=10,sizez=10;
        unsigned char* data;
        unsigned char palette[256][3]{};
    };
    unsigned char data[1000];
    for(unsigned i=0;i<1000;++i) data[i]=(i+i/10+i/100)%2 ? 255 : 1;
    Model vox{10,10,10,data};
    voxels::Builder builder;
    CHECK(builder.build(vox));
    const auto view=builder.view();
    CHECK(view.count>=1024);
    Texture light;
    light.device=1; light.light.resize(4);
    const auto run=[&](){return models::draw(s,p,view,&light,true,mvp);};
    p.dithered=true;
    for(unsigned i=0;i<512;++i) {
        mvp[12]=float(int(i%32)-15)*8;
        mvp[3]=float(int(i%3)-1);
        s.frontCW=i&1;
        for(unsigned j=0;j<3;++j) {
            u[Dither][0]=float(j);
            u[Light][0]=.1f*j;
            u[Add][3]=.2f*j;
            u[Factor][1]=.3f*j;
            u[Remap][4]=.25f*j;
            ++light.device;
            CHECK(run()==Result::Drawn);
            const auto expected=transform(p,true,mvp);
            CHECK(!std::memcmp(&expected,&submitted,sizeof expected));
            Slices slices;
            if(!faces::select(slices,s,view,ctx.array,voxels::store.revision(),expected)) slices.size=0;
            CHECK(slices.size==visible.size);
            CHECK(!std::memcmp(slices.spans,visible.spans,slices.size*sizeof(slices.spans[0])));
        }
    }
    CHECK(submissions==512*3);
    // The same model, MVP and generation may have an absent roof layer or a
    // different viewport. Verify the fully hidden result in both directions.
    auto& layer=roof::layer;
    layer.begin(16,12,1.5f,1,5.5f);
    layer.viewport=s.viewport;
    for(auto& row:layer.grid.cells) for(auto& cell:row) cell=roof::Grid::Under;
    layer.finish();
    model[5]=.125f;
    const auto calls=submissions;
    CHECK(run()==Result::Drawn && run()==Result::Drawn && submissions==calls);
    layer.ready=false;
    CHECK(run()==Result::Drawn && submissions==calls+1);
    layer.ready=true;
    CHECK(run()==Result::Drawn && submissions==calls+1);
    ++layer.viewport.x;
    CHECK(run()==Result::Drawn && submissions==calls+2);
    --layer.viewport.x;
    CHECK(run()==Result::Drawn && submissions==calls+2);
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG)
    scene_check::reference=true;
    CHECK(run()==Result::Drawn && submissions==calls+3 && !visible.size);
    scene_check::reference=false;
    CHECK(run()==Result::Drawn && submissions==calls+3);
#endif
    layer.reset();
    requested=Result::Fallback;
    CHECK(run()==Result::Fallback && run()==Result::Fallback);
    requested=Result::Failed;
    CHECK(run()==Result::Failed);
    u[FogDistance][0]=1; u[FogColor][3]=1;
    CHECK(run()==Result::Fallback);
    std::puts("PASS scenery transforms, moving views, live lighting, roof changes and fallback");
}
