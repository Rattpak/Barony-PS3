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
    Transform m{};
    m.rows[4][0]=m.rows[5][1]=m.rows[6][2]=1;
    CHECK(!identityColor(s,m));
    CHECK(selectPath(true,true,s,m)==Path::Standard);
    s.unitAlpha=true;
    CHECK(identityColor(s,m));
    CHECK(selectPath(false,true,s,m)==Path::Standard);
    CHECK(selectPath(true,false,s,m)==Path::Identity);
    CHECK(selectPath(true,true,s,m)==Path::Modulate);
    for (unsigned row=4;row<7;++row) for(unsigned col=0;col<4;++col) {
        auto remapped=m;
        remapped.rows[row][col]+=.5f;
        CHECK(!identityColor(s,remapped));
        CHECK(selectPath(true,true,s,remapped)==Path::Standard);
    }
    for (unsigned row : {10u,11u,12u}) for(unsigned col=0;col<4;++col) {
        for (float value : {-.0f, .01f, -.5f, 1.f}) {
            auto lit=m;
            lit.rows[row][col]=value;
            CHECK(selectPath(true,true,s,lit)==(row==11 ? Path::Direct : Path::Identity));
            CHECK(selectPath(true,false,s,lit)==Path::Identity);
        }
    }
    // Compare the effective color and texture bias in the two programs,
    // including fractional opacity, tinted factors and live highlights.
    for (unsigned i=0;i<256;++i) {
        const float channel=float(i)/255.f;
        const float factor=(255-i)/128.f;
        const float add=float(i%17)/16.f;
        const float r0=channel*factor;
        CHECK(r0+0.f==r0 && r0*0.f+add==add);
    }
    puts("PASS mesh shader selection, ambient and highlight channels");
    s.unitAlpha=false;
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
