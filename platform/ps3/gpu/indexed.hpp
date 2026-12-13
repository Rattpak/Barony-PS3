#pragma once
#include "mesh.hpp"
#include <cstring>

namespace barony::gpu::mesh::detail {
inline constexpr bool indexedDefault=true;
inline bool useIndices=indexedDefault;
constexpr unsigned elements=49152;
constexpr unsigned indexBytes=elements*sizeof(uint16_t);
constexpr unsigned compactLimit=vertices-indexBytes/sizeof(Vertex);
constexpr unsigned tableOffset=compactLimit*sizeof(Vertex);
static_assert(tableOffset%128==0 && tableOffset+indexBytes==vertices*sizeof(Vertex));
static_assert(elements%192==0 && elements/6*4<=65536);

// One immutable table at the tail of the same arena, reused with a different
// vertex base for each draw. Only sequential writes go to local memory.
inline void writeIndices(Vertex *arena) {
    constexpr unsigned order[]={0,1,2,0,3,1};
    alignas(128) uint16_t table[192];
    auto* out=reinterpret_cast<unsigned char*>(arena+compactLimit);
    for(unsigned i=0;i<elements;i+=192) {
        for(unsigned j=0;j<192;++j) table[j]=(i+j)/6*4+order[j%6];
        std::memcpy(out+i*sizeof(uint16_t),table,sizeof(table));
    }
}

// Match the original triangle order, including color and all four coordinates.
// Any mismatch invalidates the entire packed model, even on its last face.
inline bool compact(Vertex* v,unsigned count) {
    if(count%6) return false;
    for(unsigned i=0,j=0;i<count;i+=6,j+=4) {
        if(std::memcmp(v+i,v+i+3,sizeof(Vertex)) ||
           std::memcmp(v+i+1,v+i+5,sizeof(Vertex))) return false;
        if(i!=j) std::memmove(v+j,v+i,3*sizeof(Vertex));
        std::memcpy(v+j+3,v+i+4,sizeof(Vertex));
    }
    return true;
}

// The caller always reserves room for the flat representation. Nothing in
// this uncommitted area is visible to pending draws if we have to retry.
inline bool uploadModel(const Source& s,Vertex* out,bool indexed) {
    alignas(128) Vertex staging[192];
    for(unsigned i=0;i<s.count;) {
        unsigned n=s.count-i<192 ? s.count-i : 192;
        s.pack(s.data,i,n,staging);
        if(indexed && !compact(staging,n)) return false;
        unsigned written=indexed ? n/6*4 : n;
        std::memcpy(out,staging,written*sizeof(Vertex));
        out+=written;
        i+=n;
    }
    return true;
}
}
