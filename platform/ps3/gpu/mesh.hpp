#pragma once
#include "gpu.hpp"
#include <cstring>

#ifndef BARONY_PS3_FAST_MESH
#define BARONY_PS3_FAST_MESH 1
#endif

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
    bool unitAlpha=false; // pack always writes 1.f in vertex.color.w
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
// mesh_identity.vp fuses the RGB modulation and alpha into one MUL.
// Keep arbitrary remaps and unknown vertex alpha on the original program.
inline bool identityColor(const Source& source,const Transform& transform) {
    static constexpr float rgb[3][4]={{1,0,0,0},{0,1,0,0},{0,0,1,0}};
    return source.unitAlpha && !std::memcmp(transform.rows+4,rgb,sizeof(rgb));
}

enum class Path : uint8_t { Standard, Identity, Direct, Modulate };
inline Path selectPath(bool fast, bool textured, const Source& source, const Transform& transform) {
    if (!fast || !identityColor(source,transform)) return Path::Standard;
    // Textured models without ambient or solid addends can pass c[11]
    // straight through, including nonzero highlights. Keep bright models
    // and any nonzero channel (including alpha) on the full lighting path.
    static constexpr float zero[4]{};
    if (textured && !std::memcmp(transform.rows[10],zero,sizeof zero) &&
        !std::memcmp(transform.rows[12],zero,sizeof zero)) {
        // Only a literal all-positive-zero additive color can omit the
        // second varying. Preserve fractional opacity in the first color.
        return std::memcmp(transform.rows[11],zero,sizeof zero) ? Path::Direct : Path::Modulate;
    }
    return Path::Identity;
}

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
