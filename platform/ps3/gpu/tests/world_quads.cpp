// g++ -std=c++17 -O2 -Wall -Wextra -Werror platform/ps3/gpu/tests/world_quads.cpp
#include "../world_quads.hpp"
#include "../flip.hpp"
#include <array>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

namespace {
using barony::gpu::Vertex;
using barony::gpu::detail::FlipState;
namespace quads=barony::gpu::detail::quads;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)
constexpr unsigned streamSize=49152;
constexpr unsigned expected[]={0,1,2,0,2,3};

void bounds() {
    for(unsigned remaining=0;remaining<=streamSize;remaining+=3) {
        for(unsigned count=4;count<=300;count+=4) {
            const auto span=quads::span(count,remaining);
            CHECK(span.vertices<=count && span.vertices%4==0);
            CHECK(span.indices<=quads::elements && span.indices==span.vertices/4*6);
            CHECK(span.advance>=span.vertices && span.advance-span.vertices<3);
            CHECK(span.advance<=remaining && span.advance%3==0);
            CHECK((remaining<4)==(span.vertices==0));
        }
    }
    const auto large=quads::span(std::numeric_limits<size_t>::max()/4*4,streamSize);
    CHECK(large.vertices==256 && large.indices==384 && large.advance==258);
}

void mixed(const std::vector<Vertex>& input,bool split,unsigned back) {
    FlipState flip;
    flip.stream=split;
    const unsigned capacity=flip.capacity(streamSize), lane=flip.first(streamSize,back);
    CHECK(lane+capacity<=streamSize);
    std::vector<Vertex> memory(streamSize);
    std::array<uint16_t,quads::elements> table{};
    quads::write(table.data());
    // Leave a single triangle at the end. The initial quad must fence,
    // then the mixed sequence must continue through further wraps.
    unsigned cursor=capacity-3, wraps=0, submitted=0;
    size_t read=0;
    for(unsigned draw=0;read<input.size();++draw) {
        const size_t request=4*((draw*313u)%730+1);
        size_t left=std::min(request,input.size()-read);
        while(left) {
            if(capacity-cursor<4) { cursor=0; ++wraps; }
            const auto span=quads::span(left,capacity-cursor);
            CHECK(span.vertices && span.vertices<=left && cursor+span.advance<=capacity);
            auto* dst=memory.data()+lane+cursor;
            std::memcpy(dst,input.data()+read,span.vertices*sizeof(Vertex));
            for(unsigned i=0;i<span.indices;++i) {
                CHECK(table[i]<span.vertices);
                CHECK(!std::memcmp(dst+table[i],&input[read+i/6*4+expected[i%6]],sizeof(Vertex)));
            }
            submitted+=span.indices;
            read+=span.vertices;
            left-=span.vertices;
            cursor+=span.advance;
            CHECK(cursor%3==0);
        }
        // Simulate an ordinary draw beginning at the restored lane base.
        unsigned flat=3*(draw%127+1);
        while(flat) {
            if(cursor==capacity) { cursor=0; ++wraps; }
            const auto n=std::min(flat,capacity-cursor);
            CHECK(n>0 && n%3==0 && cursor+n<=capacity);
            cursor+=n;
            flat-=n;
        }
    }
    CHECK(wraps>2 && submitted==input.size()/4*6);
}

void fallback(const std::vector<Vertex>& input) {
    unsigned count=0;
    const auto compare=[&](const Vertex* data,unsigned n) {
        CHECK(n && n<=96 && n%6==0);
        for(unsigned i=0;i<n;++i,++count) {
            const size_t index=count/6*4+expected[count%6];
            CHECK(index<input.size() && !std::memcmp(&input[index],data+i,sizeof(Vertex)));
        }
        return true;
    };
    CHECK(quads::expand(nullptr,0,compare));
    CHECK(!quads::expand(nullptr,4,compare));
    CHECK(!quads::expand(input.data(),3,compare));
    CHECK(!count && quads::expand(input.data(),input.size(),compare));
    CHECK(count==input.size()/4*6);
    unsigned calls=0;
    CHECK(!quads::expand(input.data(),input.size(),[&](const Vertex*,unsigned) { return ++calls<2; }));
    CHECK(calls==2);
}
} // namespace

int main() {
    bounds();
    std::vector<Vertex> input(streamSize*3+4);
    for(unsigned i=0;i<input.size();++i) {
        const float v=float(i);
        input[i]={v,-v,1-v,2*v,v/9,-v/8,v+.5f,1.f,v/13,i%2 ? -.0f : .0f};
    }
    for(bool split:{false,true}) for(unsigned back:{0u,1u}) mixed(input,split,back);
    fallback(input);
    std::puts("PASS world ABC/ACD bytes, two stream lanes, mixed draws, wrap and bounded fallback");
}
