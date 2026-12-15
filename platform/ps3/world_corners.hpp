#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace barony::render::corners {
constexpr unsigned bits = 6;
constexpr unsigned slots = 1u << bits;
constexpr unsigned batch = 384;
// An ordinary reference addresses one of the 384 entries in this batch.
// On first use only, encode X/Z and the two common heights without
// increasing the VAO budget. Other heights can still share grid lighting.
constexpr unsigned lower = 0x4000; // Y = -16
constexpr unsigned upper = 0x8000; // Y = +16
constexpr unsigned grid = lower | upper; // both set for any other Y
constexpr unsigned gridBits = 7;
constexpr unsigned gridSide = 1u << gridBits;
static_assert(batch<lower && gridSide*gridSide<=lower);
constexpr unsigned maxInputs = 2048;
constexpr unsigned budget = 128 * 1024;
inline unsigned bytes = 0;
// A packed world draw needs at most four additional references per six
// originals. Keep the original plan quota available even for mixed VAOs.
constexpr unsigned quadBudget = budget / 6 * 4;
inline unsigned quadBytes = 0;
inline unsigned contextEpoch = 1;
// The GL bridge clears ownership before changing or freeing these texels.
// A byte-identical lightmap upload can keep the cached interpolation.
inline const float* sampledLightmap = nullptr;
inline void forgetLightmap(const float* data) {
    if (sampledLightmap == data) sampledLightmap = nullptr;
}
#ifdef BARONY_PS3_DEBUG_PROFILE
inline bool enabled = true;
#ifndef __PPU__
// The recording fixture checks that its comparison actually reused corners.
inline unsigned hits = 0;
#endif
#else
inline constexpr bool enabled = true;
#endif

#ifdef BARONY_TEST_WORLD_CHUNKS
inline bool indexed = true;
inline bool failAllocation = false;
inline unsigned builds = 0;
inline unsigned direct = 0;
inline unsigned clipHits = 0;
inline unsigned lightMisses = 0;
inline unsigned reusedChunks = 0;
inline unsigned filteredRelights = 0;
inline unsigned depthVertices = 0;
#else
inline constexpr bool indexed = true;
#endif

// One VAO owns a bounded list of references to earlier vertices within the
// same GPU batch. Only exactly identical position and RGB bytes may share a
// transform. UV, projection, fog, lighting and dithering remain live.
class Plan {
    using Ref = std::uint16_t;
    Ref* refs = nullptr;
    unsigned length = 0;
    std::uint64_t positionVersion = 0, colorVersion = 0;
    std::uint64_t uvVersion = 0, quadVersion = 0;
    bool plain = false, white = false;
    bool active = false, quadLayout = false, quadUV = false;
    unsigned minX=0,minZ=0,maxX=0,maxZ=0;

    void reset() noexcept {
        if (refs) {
            bytes -= length * sizeof(Ref);
            if (quadLayout) quadBytes -= length/6 * 4 * sizeof(Ref);
            std::free(refs);
            refs = nullptr;
        }
        quadLayout = false;
        quadVersion = 0;
    }
    template<unsigned components>
    bool duplicates(const unsigned char* data) const noexcept {
        constexpr unsigned stride = components * sizeof(float);
        for (unsigned i=0; i<length; i+=6) {
            const auto* face = data + i*stride;
            if (std::memcmp(face,face+3*stride,stride) ||
                std::memcmp(face+2*stride,face+4*stride,stride)) return false;
        }
        return true;
    }
    void buildQuadRefs() noexcept {
        static_assert(batch%6==0);
        constexpr unsigned kept[] = {0,1,2,5};
        constexpr unsigned corner[] = {0,1,2,0,2,3};
        auto* dst = refs + length;
        for (unsigned i=0; i<length; i+=6) {
            for (unsigned k : kept) {
                const Ref r = refs[i+k];
                // Grid tokens carry coordinates. Ordinary references already
                // restart at each 384-input boundary, now 256 destinations.
                *dst++ = (r&grid) ? r : Ref(r/6*4 + corner[r%6]);
            }
        }
    }
    void build(const unsigned char* positions, const unsigned char* colors) noexcept {
        constexpr unsigned stride = 3 * sizeof(float);
        constexpr float neutral[]{1,1,1};
        white = true;
        minX=minZ=gridSide;
        maxX=maxZ=0;
        constexpr unsigned binBits = 9;
        constexpr unsigned bins = 1u << binBits;
        static_assert(batch < bins && batch % 3 == 0);
        for (unsigned start = 0; start < length; start += batch) {
            Ref table[bins]{};
            for (unsigned i = start; i < length && i < start + batch; ++i) {
                const auto* point = positions + i * stride;
                std::uint32_t xyz[3];
                std::memcpy(xyz, point, stride);
                const auto hash = xyz[0]*0x45d9f3bu + xyz[1]*0x119de1f3u + xyz[2]*0x3449f5u;
                unsigned bin = hash >> (32 - binBits);
                while (table[bin]) {
                    const unsigned prior = start + table[bin] - 1;
                    if (!std::memcmp(point, positions + prior*stride, stride) &&
                        !std::memcmp(colors + i*stride, colors + prior*stride, stride)) break;
                    bin = (bin + 1) % bins;
                }
                if (table[bin]) {
                    refs[i] = Ref(table[bin] - 1);
                    continue;
                }
                table[bin] = Ref(i - start + 1);
                if (white && std::memcmp(colors + i*stride, neutral, stride)) white = false;
                refs[i] = Ref(i - start);
                float p[3];
                std::memcpy(p, point, stride);
                const float x = p[0]/32.f, z = p[2]/32.f;
                // Include the map origin, but keep negative zero and values
                // that underflow on division out of the shared clip cache.
                if (x>=0 && x<gridSide && z>=0 && z<gridSide &&
                    !((xyz[0]|xyz[2])&0x80000000u) &&
                    p[0]==32.f*unsigned(x) && p[2]==32.f*unsigned(z)) {
                    refs[i] = Ref((p[1]==-16.f ? lower : p[1]==16.f ? upper : grid)
                                  | unsigned(x) | (unsigned(z)<<gridBits));
                    if(unsigned(x)<minX) minX=unsigned(x);
                    if(unsigned(z)<minZ) minZ=unsigned(z);
                    if(unsigned(x)>maxX) maxX=unsigned(x);
                    if(unsigned(z)>maxZ) maxZ=unsigned(z);
                } else maxX=gridSide;
            }
        }
    }
public:
    unsigned quadSlot=0;
    Plan() = default;
    Plan(const Plan&) = delete;
    Plan& operator=(const Plan&) = delete;
    ~Plan() { reset(); }
    bool allWhite() const noexcept { return white; }
    // A grid corner samples the texels on either side. Include the
    // one-texel border, clamped in exactly the same way as lighting().
    bool lightBounds(unsigned w,unsigned h,unsigned& x,unsigned& z,unsigned& dx,unsigned& dz) const {
        if(maxX>=gridSide || maxX>w || maxZ>h || maxX-minX>4 || maxZ-minZ>4) return false;
        x=minX ? minX-1 : 0;
        z=minZ ? minZ-1 : 0;
        dx=maxX+(maxX<w)-x;
        dz=maxZ+(maxZ<h)-z;
        // The clamped scalar path still multiplies the second texel
        // by zero when the entire wall lies on the outer map edge.
        if(!maxX && w>1) dx=2;
        if(!maxZ && h>1) dz=2;
        return true;
    }

    // Position and color equality were verified when get built this plan.
    // UV uploads have their own lifetime, independent of the animation test.
    bool quads(const unsigned char* uv, std::uint64_t version) noexcept {
        if (!active || !quadLayout || !uv || !version) {
            quadVersion = 0;
            return false;
        }
        if (version != quadVersion) {
            quadUV = duplicates<2>(uv);
            quadVersion = version;
        }
        return quadUV;
    }
    const Ref* quadRefs() const noexcept {
        return quadVersion && quadUV ? refs+length : nullptr;
    }

    // Only animated atlas coordinates use U <= -1. A UV-only upload
    // invalidates this property without rebuilding the position references.
    bool plainUVs(const unsigned char* uv, std::uint64_t version) noexcept {
        if (version != quadVersion) quadVersion = 0;
        if (!version) return false;
        if (version == uvVersion) return plain;
        uvVersion = version;
        plain = true;
        for (unsigned i = 0; i < length; ++i) {
            float u;
            std::memcpy(&u, uv + 2*i*sizeof(float), sizeof u);
            if (u <= -1.f) {
                plain = false;
                break;
            }
        }
        return plain;
    }

    const Ref* get(unsigned count, const unsigned char* positions, std::uint64_t position,
                   const unsigned char* colors, std::uint64_t color) noexcept {
        active = count && count<=maxInputs && positions && colors && position && color;
        if (!active) {
            quadVersion = 0;
            return nullptr;
        }
        if (position == positionVersion && color == colorVersion && count == length) return refs;
        reset();
        uvVersion = 0;
        positionVersion = position;
        colorVersion = color;
        length = count;
        const unsigned size = length * sizeof(Ref);
        if (size > budget - bytes) return nullptr;
#ifdef BARONY_TEST_WORLD_CHUNKS
        if (failAllocation) return nullptr;
        ++builds;
#endif
        const unsigned extra = length/6 * 4 * sizeof(Ref);
        quadLayout = length%6==0 && extra<=quadBudget-quadBytes &&
                     duplicates<3>(positions) && duplicates<3>(colors);
        // Allocate the optional tail once with the original plan. If it
        // cannot fit, retain the ordinary six-input path when possible.
        refs = static_cast<Ref*>(std::malloc(size + (quadLayout ? extra : 0)));
        if (!refs && quadLayout) {
            quadLayout = false;
            refs = static_cast<Ref*>(std::malloc(size));
        }
        if (!refs) return nullptr; // Keep the allocation-free path until the next upload.
        bytes += size;
        build(positions, colors);
        if (quadLayout) {
            quadBytes += extra;
            buildQuadRefs();
        }
        return refs;
    }
};
} // namespace barony::render::corners
