#pragma once
#include "gpu.hpp"

namespace barony::gpu::mesh {
// Compact immutable model vertices in local memory. Supplies homogeneous w
// explicitly, so projection never depends on the missing-component default.
struct Vertex { float x,y,z,w,r,g,b,a; };
static_assert(sizeof(Vertex)==32);
using Pack=void (*)(const void*, unsigned first, unsigned count, Vertex* destination);
// Optional intervals of complete faces within an immutable model. The cache
// still holds the entire model so a different view never requires an upload.
struct Slices {
    struct Span { unsigned first, count; };
    Span spans[3];
    unsigned size=0;
    bool valid(unsigned vertices) const {
        if (!size || size>3) return false;
        unsigned end=0;
        for (unsigned i=0;i<size;++i) {
            const auto& s=spans[i];
            if (s.first<end || s.first>vertices || !s.count || s.count>vertices-s.first ||
                s.first%6 || s.count%6) return false;
            end=s.first+s.count;
        }
        return true;
    }
};
struct Source {
    uint32_t slot,revision,count;
    const void *data;
    Pack pack;
    const Slices *visible=nullptr;
};
struct Transform {
    // Four model-view-projection rows, three RGB remap rows, two UV rows
    // and four vectors for modulation, ambient, textured and solid addends.
    float rows[13][4]{};
};
enum class Result { Drawn, Fallback, Failed };
Result draw(const State&,const Source&,const Transform&,bool scene);
struct Stats { uint32_t hits,misses,uploaded,used,wraps; };
Stats stats();

namespace detail {
constexpr unsigned vertices=524288;
struct Cache {
    struct Entry { uint32_t slot,revision,count,first:31,indexed:1; };
    static_assert(sizeof(Entry)==16);
    static constexpr unsigned size=8192;
    Entry entries[size]{};
    unsigned used=0;
    Entry& find(const Source &s) { return entries[s.slot%size]; }
    bool resident(const Source &s) {
        const auto& e=find(s);
        return e.slot==s.slot && e.revision==s.revision && e.count==s.count && s.count;
    }
    bool fits(unsigned count, unsigned limit=vertices) const {
        return used<=limit && count<=limit-used;
    }
    // Caller must finish pending draws before resetting the arena.
    void reset() {
        for(auto& e:entries) e={};
        used=0;
    }
    void insert(const Source &s,bool indexed=false) {
        find(s)={s.slot,s.revision,s.count,used,indexed};
        used+=indexed ? s.count/6*4 : s.count;
    }
};
}
}
