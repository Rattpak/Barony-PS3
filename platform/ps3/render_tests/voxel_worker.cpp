// Check the worker's packed answers against the original PPU test. Use
// truncating arithmetic on the worker side to exercise the tile edge guard.
#include "../spu/voxel.h"
#include "../roof_models.hpp"
#include <array>
#include <cfenv>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace {
using namespace barony::render::roof;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)

Layer ref{};
RoofCells grid{};
VoxelPacket packet{};
unsigned shown=0,hidden=0,rechecked=0;

// Keep the two arithmetic paths separate even in an optimized test build.
[[gnu::noinline]] void run(const VoxelJob& job,VoxelResult* out) {
    voxel_solve(&job,&grid,&packet,out);
}

VoxelResult compare(const VoxelJob& job) {
    ref.x=job.x; ref.z=job.z;
    ref.width=ref.solution.width=job.w;
    ref.height=ref.solution.height=job.h;
    static_assert(sizeof ref.solution.cells==sizeof grid.row);
    std::memcpy(ref.solution.cells,grid.row,sizeof grid.row);
    std::array<VoxelResult,VOXEL_INSTANCES+1> result;
    result.fill({UINT64_MAX,UINT64_MAX});
    CHECK(std::fesetround(FE_TOWARDZERO)==0);
    run(job,result.data());
    CHECK(std::fesetround(FE_TONEAREST)==0);
    CHECK(result[job.count].hidden==UINT64_MAX && result[job.count].uncertain==UINT64_MAX);
    for(unsigned i=0;i<job.count;++i) {
        const auto& o=packet.object[i];
        const auto& r=result[i];
        const uint64_t mask=o.count==64 ? UINT64_MAX : (UINT64_C(1)<<o.count)-1;
        CHECK(!(r.uncertain&r.hidden) && !((r.uncertain|r.hidden)&~mask));
        uint64_t expected=0;
        for(unsigned j=0;j<o.count;++j) {
            const auto& s=packet.section[o.begin+j];
            const Pose::Section section{s.x0,s.z0,s.x1,s.z1,s.first};
            const uint64_t bit=UINT64_C(1)<<j;
            if(Instance::obscured(ref,section,o.x,o.z)) expected|=bit;
            if(r.uncertain&bit) ++rechecked;
            else if(r.hidden&bit) ++hidden;
            else ++shown;
        }
        CHECK((r.hidden|(r.uncertain&expected))==expected);
    }
    return result[0];
}

void boundaries() {
    VoxelJob job{BARONY_VOXEL,16,16,1,sizeof packet,4.5f,4.5f};
    packet.object[0]={8.5f,8.5f,0,1};
    auto single=[&](VoxelSection s) {
        packet.section[0]=s;
        return compare(job);
    };
    const VoxelSection center{0,0,.1f,.1f,.5f};
    auto r=single(center);
    CHECK(!r.hidden && !r.uncertain);
    for(auto& row:grid.row) for(auto& cell:row) cell=0x4000;
    r=single(center);
    CHECK(r.hidden==1 && !r.uncertain);
    // Halfway to the box, a projected edge plus its margin is exactly
    // 6 or 7. Test each of the four boundaries independently.
    CHECK(single({-.94f,0,0,0,.5f}).uncertain);
    CHECK(single({0,-.94f,0,0,.5f}).uncertain);
    CHECK(single({0,0,.94f,0,.5f}).uncertain);
    CHECK(single({0,0,0,.94f,.5f}).uncertain);
    packet.object[0]={.5f,15.5f,0,1};
    CHECK(single({-.5f,0,0,0,.97f}).uncertain);
    CHECK(single({0,0,0,.5f,.97f}).uncertain);
    // The last instance shares all 64 groups with the first, including
    // the highest bit and the last section of a completely filled packet.
    job.count=VOXEL_INSTANCES;
    for(auto& o:packet.object) o={8.5f,8.5f,VOXEL_SECTIONS-64,64};
    for(auto& s:packet.section) s=center;
    CHECK(compare(job).hidden==UINT64_MAX);
    packet.section[VOXEL_SECTIONS-1].x0=-.94f;
    CHECK(compare(job).uncertain==(UINT64_C(1)<<63));
}

void randomized() {
    std::mt19937 random(0x5beef);
    auto unit=[&] { return float(random()>>8)*0x1p-24f; };
    for(unsigned trial=0;trial<240;++trial) {
        const unsigned w=1+trial%64,h=1+(trial*37)%64;
        VoxelJob job{BARONY_VOXEL,w,h,1+trial%VOXEL_INSTANCES,sizeof packet,
                     (.001f+unit()*.998f)*w,(.001f+unit()*.998f)*h};
        for(auto& row:grid.row) for(auto& cell:row) cell=uint16_t(random());
        for(auto& s:packet.section) {
            const float x=unit()-1,z=unit()-1;
            const float first[]={.97f,.970001f,.969999f,2.f,.5f,.26f+unit()*.71f};
            s={x,z,x+unit()*1.009f,z+unit()*1.009f,first[random()%6]};
        }
        for(unsigned i=0;i<job.count;++i) {
            const unsigned n=(trial+i)%65;
            const unsigned begin=random()%(VOXEL_SECTIONS-n+1);
            packet.object[i]={unit()*w,unit()*h,begin,n};
        }
        compare(job);
    }
}
}

int main() {
    static_assert(sizeof(VoxelPacket)<=VOXEL_PAYLOAD);
    boundaries();
    randomized();
    CHECK(shown && hidden && rechecked);
    std::printf("PASS voxel worker visible=%u hidden=%u rechecked=%u\n",shown,hidden,rechecked);
}
