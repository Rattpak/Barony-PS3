#pragma once
#include "../world_batch.hpp"

namespace barony::spu {
alignas(128) WorldPacket worldIn{};
alignas(128) struct { WorldPacket packet; WorldFrustum table; } worldOut{};
bool held=false, stalled=false, failJob=false;
unsigned sent=0, consumed=0;
bool ready(){return !held && !stalled;}
bool done(){return held && !stalled;}
void* input(){CHECK(ready());return &worldIn;}
const void* output(){CHECK(ready());return &worldOut;}
bool submit(unsigned count,unsigned bytes,unsigned out,const void* params,unsigned size){
    CHECK(ready() && count==1 && bytes==sizeof worldIn && out==sizeof worldOut.packet);
    CHECK(size==sizeof(WorldJob));
    const auto& job=*static_cast<const WorldJob*>(params);
    CHECK(job.kind==BARONY_WORLD);
    if(failJob) return false;
    world_solve(&job,&worldIn,&worldOut.packet);
    if(job.farW>0) world_frustum(&job,&worldOut.table);
    held=true;
    ++sent;
    return true;
}
bool finish(unsigned timeout){
    CHECK(!timeout && held);
    held=false;
    if(!stalled) ++consumed;
    return !stalled;
}
}
