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
// On first use only, the high bit can instead identify an exact X/Z tile
// corner. Two seven-bit coordinates fit without increasing the VAO budget.
constexpr unsigned grid = 0x8000;
constexpr unsigned gridBits = 7;
constexpr unsigned gridSide = 1u << gridBits;
static_assert(batch<grid && gridSide*gridSide<=grid);
constexpr unsigned maxInputs = 2048;
constexpr unsigned budget = 128 * 1024;
inline unsigned bytes = 0;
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
    std::uint64_t uvVersion = 0;
    bool plain = false;

    void reset() noexcept {
        if (refs) {
            bytes -= length * sizeof(Ref);
            std::free(refs);
            refs = nullptr;
        }
    }
    void build(const unsigned char* positions, const unsigned char* colors) noexcept {
        constexpr unsigned stride = 3 * sizeof(float);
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
                refs[i] = Ref(i - start);
                float p[3];
                std::memcpy(p, point, stride);
                const float x = p[0]/32.f, z = p[2]/32.f;
                if (x>0 && x<gridSide && z>0 && z<gridSide &&
                    x==unsigned(x) && z==unsigned(z))
                    refs[i] = Ref(grid | unsigned(x) | (unsigned(z)<<gridBits));
            }
        }
    }
public:
    Plan() = default;
    Plan(const Plan&) = delete;
    Plan& operator=(const Plan&) = delete;
    ~Plan() { reset(); }

    // Only animated atlas coordinates use U <= -1. A UV-only upload
    // invalidates this property without rebuilding the position references.
    bool plainUVs(const unsigned char* uv, std::uint64_t version) noexcept {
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
        if (!count || count > maxInputs || !position || !color) return nullptr;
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
        refs = static_cast<Ref*>(std::malloc(size));
        if (!refs) return nullptr; // Keep the allocation-free path until the next upload.
        bytes += size;
        build(positions, colors);
        return refs;
    }
};
} // namespace barony::render::corners
