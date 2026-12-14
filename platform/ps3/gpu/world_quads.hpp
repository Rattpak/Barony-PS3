#pragma once
#include "gpu.hpp"
#include <cstring>

namespace barony::gpu::detail::quads {
// Chunk::build emits ABC, ACD. This is a different order from voxel meshes.
// One aligned RSX table covers a full 384-index world batch.
constexpr unsigned limit=64, elements=limit*6, bytes=elements*sizeof(uint16_t);
constexpr unsigned order[]={0,1,2,0,2,3};
static_assert(limit*4<=65536 && bytes%128==0);
inline void write(void* destination) {
    alignas(128) uint16_t table[elements];
    for(unsigned i=0;i<elements;++i) table[i]=uint16_t(i/6*4+order[i%6]);
    std::memcpy(destination,table,bytes);
}

struct Span { unsigned vertices, indices, advance; };
// The shared lane also accepts ordinary triangles. Its cursor and capacity
// stay divisible by three, so rounding up can never cross the lane end.
inline Span span(size_t count,unsigned available) {
    unsigned n=available<limit*4 ? available : limit*4;
    if(count<n) n=unsigned(count);
    n-=n%4;
    return {n,n/4*6,(n+2)/3*3};
}

// An unavailable table must leave the original stream path usable. Keep
// expansion bounded even for a submission larger than the whole stream.
template<class Emit>
bool expand(const Vertex* v,size_t count,Emit emit) {
    if(count%4 || (!v && count)) return false;
    constexpr unsigned batch=16;
    Vertex out[batch*6];
    while(count) {
        const unsigned n=count<batch*4 ? unsigned(count) : batch*4;
        const unsigned emitted=n/4*6;
        for(unsigned i=0;i<emitted;++i) out[i]=v[i/6*4+order[i%6]];
        if(!emit(out,emitted)) return false;
        count-=n;
        v+=n;
    }
    return true;
}
} // namespace barony::gpu::detail::quads
