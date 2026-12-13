#include "../indexed.hpp"
#include <cstdio>
#include <vector>
using namespace barony::gpu::mesh;
using namespace barony::gpu::mesh::detail;
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while(0)

void pack(const void *data,unsigned first,unsigned n,Vertex *out) {
    std::memcpy(out,static_cast<const Vertex*>(data)+first,sizeof(Vertex)*n);
}

int main() {
    std::vector<Vertex> arena(vertices);
    writeIndices(arena.data());
    std::vector<uint16_t> indices(elements);
    std::memcpy(indices.data(),arena.data()+compactLimit,indexBytes);
    CHECK(indices.back()==32765 && indices[elements-2]==32767);
    constexpr unsigned count=elements*5+6;
    std::vector<Vertex> flat(count);
    constexpr unsigned order[]={0,2,3,0,1,2};
    for(unsigned i=0;i<count;++i) {
        float f=static_cast<float>(i/6*4+order[i%6]);
        flat[i]={f,f+1,f+2,1,f+3,f+4,f+5,0};
    }
    Cache c;
    Source s{4,23,count,flat.data(),pack};
    CHECK(c.fits(count,compactLimit) && !c.fits(compactLimit+1,compactLimit));
    CHECK(uploadModel(s,arena.data(),true));
    c.insert(s,true);
    CHECK(c.resident(s) && c.find(s).indexed && c.used==count/6*4);
    for(unsigned i=0;i<count;++i) {
        const unsigned index=i/elements*(elements/6*4)+indices[i%elements];
        CHECK(index<c.used && !std::memcmp(&flat[i],&arena[index],sizeof(Vertex)));
    }
    ++s.revision;
    CHECK(!c.resident(s) && c.fits(s.count,compactLimit));
    flat.back().a=-0.0f;
    CHECK(!uploadModel(s,arena.data()+c.used,true));
    CHECK(uploadModel(s,arena.data()+c.used,false));
    c.insert(s);
    CHECK(!c.find(s).indexed && !std::memcmp(flat.data(),arena.data()+c.find(s).first,count*sizeof(Vertex)));
    c.reset();
    CHECK(!c.resident(s) && !std::memcmp(indices.data(),arena.data()+compactLimit,indexBytes));
    flat[3].x=42;
    CHECK(!compact(flat.data(),6) && !compact(flat.data(),3));
    puts("PASS indexed mesh equivalence, cache, fallback and chunk boundaries");
    return 0;
}
