#include "../voxel_batch.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)

namespace barony::spu {
alignas(128) unsigned char source[inputBytes]{};
VoxelResult results[VOXEL_INSTANCES]{};
bool pending=false,late=false,drop=false;
bool ready() { return !pending && !late; }
bool done() { return pending && !late; }
void* input() { CHECK(ready()); return source; }
const void* output() { CHECK(ready()); return results; }
bool submit(unsigned count,unsigned in,unsigned out,const void* params,unsigned bytes) {
    CHECK(ready() && count==1 && bytes==sizeof(VoxelJob));
    const auto& job=*static_cast<const VoxelJob*>(params);
    CHECK(job.kind==BARONY_VOXEL && in==job.w*128 && out==job.count*sizeof(VoxelResult));
    CHECK(job.bytes<=sizeof(VoxelPacket) && !(job.bytes&15));
    if(drop) return false;
    RoofCells cells{};
    VoxelPacket packet{};
    std::memcpy(&cells,source,in);
    std::memcpy(&packet,source+VOXEL_PAYLOAD,job.bytes);
    voxel_solve(&job,&cells,&packet,results);
    pending=true;
    return true;
}
bool finish(unsigned timeout) {
    CHECK(pending && !timeout);
    pending=false;
    return !late;
}
}

int main() {
    using namespace barony;
    using render::roof::VoxelBatch;
    VoxelBatch b{};
    RoofCells grid{};
    const auto frame=[&](unsigned n,float height=1.f){ b.begin(n,3.25f,height,3.25f,10,10,&grid); };
    VoxelSection s[64]{};
    for(auto& v:s) v={-.1f,-.1f,.1f,.1f,.5f};
    VoxelBatch::Span span{};
    auto enqueue=[&](){
        for(unsigned i=0;i<4;++i) CHECK(b.add(span,s,64,5.25f,5.25f)==i);
        CHECK(b.sections==64);
    };
    frame(1); enqueue();
    grid.row[4][4]=0x4000;
    frame(2);
    CHECK(b.pending && !b.get(0,0) && !b.get(1,4));
    spu::late=true;
    CHECK(!b.get(1,0));
    spu::late=false;
    CHECK(b.get(1,0) && b.get(1,0)->hidden==UINT64_MAX);
    CHECK(!b.pending && spu::ready());
    enqueue();
    frame(3,2.f);
    CHECK(!b.get(2,0) && !b.pending); // changed eye height
    enqueue();
    frame(4,2.f);
    spu::late=true;
    b.finish(true);
    CHECK(!b.get(3,0));
    enqueue(); frame(5,2.f);
    CHECK(!b.pending && !b.get(4,0));
    spu::late=false;
    spu::drop=true;
    enqueue(); frame(6,2.f);
    CHECK(!b.pending && !b.get(5,0));
    for(unsigned i=0;i<VOXEL_INSTANCES;++i) CHECK(b.add(span,s,64,5,5)==i);
    CHECK(b.add(span,s,64,5,5)==VOXEL_INSTANCES);
    frame(7);
    for(unsigned i=0;i<VOXEL_SECTIONS/64;++i) {
        span={};
        CHECK(b.add(span,s,64,5,5)==i);
    }
    span={};
    CHECK(b.add(span,s,64,5,5)==VOXEL_INSTANCES);
    std::puts("PASS voxel batch reuse, stale tickets, bounds and PPU fallback");
}
