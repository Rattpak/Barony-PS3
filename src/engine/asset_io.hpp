#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>

// Slab VOX and Barony LMP store numeric fields little-endian. Read unaligned
// bytes without aliasing. FileBase::read returns the count in whole elements.
namespace barony::assets {
struct Free {
    void operator()(void* p) const { std::free(p); }
};

inline std::uint32_t little32(const unsigned char* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
        (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

template<class Source> class Reader {
    Source& file;
    std::size_t length;
    std::size_t pos = 0;
public:
    const char* error = nullptr;
    explicit Reader(Source& stream) : file(stream), length(stream.size()) {}
    bool fail(const char* message) {
        if (!error) error = message;
        return false;
    }
    std::size_t tell() const { return pos; }
    std::size_t remaining() const { return length - pos; }
    bool seek(std::size_t offset) {
        if (error) return false;
        if (offset == pos) return true;
        if (offset >= length || offset > std::size_t(PTRDIFF_MAX) ||
            file.seek(static_cast<std::ptrdiff_t>(offset), Source::SeekMode::SET) != 0)
            return fail("invalid file offset");
        pos = offset;
        return true;
    }
    bool bytes(void* dst, std::size_t n) {
        if (error) return false;
        if (!dst || n > remaining() || file.read(dst, 1, n) != n) return fail("truncated record");
        pos += n;
        return true;
    }
    bool read(void* dst, std::size_t width, std::size_t count) {
        if (width != 4 && width != 8) return fail("unsupported numeric field size");
        if (count > remaining() / width) return fail("truncated numeric field");
        if (!bytes(dst, count * width)) return false;
        auto p = static_cast<unsigned char*>(dst);
        for (std::size_t i = 0; i < count; ++i, p += width) {
            if (width == 4) {
                const auto value = little32(p);
                std::memcpy(p, &value, sizeof(value));
            } else {
                const auto value = little32(p) | (std::uint64_t(little32(p + 4)) << 32);
                std::memcpy(p, &value, sizeof(value));
            }
        }
        return true;
    }
    template<class Real> bool yaw(Real& field) {
        static_assert(sizeof(double) == 8, "LMP yaw is binary64");
        double value;
        if (!read(&value, 8, 1)) return false;
        field = static_cast<Real>(value);
        return true;
    }
};

template<class Source, class Voxel>
bool readSlab(Reader<Source>& in, Voxel& out) {
    static_assert(sizeof(out.palette) == 768);
    std::int32_t dims[3];
    if (!in.read(dims, 4, 3)) return false;
    if (dims[0] == 0x20584f56) return in.fail("expected Slab VOX, found MagicaVoxel");
    std::size_t volume = 1;
    for (auto dim : dims) {
        if (dim <= 0 || volume > std::size_t(INT32_MAX) / std::size_t(dim))
            return in.fail("invalid VOX dimensions");
        volume *= std::size_t(dim);
    }
    if (in.remaining() != volume + sizeof(out.palette)) return in.fail("invalid VOX payload size");
    std::unique_ptr<unsigned char, Free> cells(static_cast<unsigned char*>(std::malloc(volume)));
    if (!cells) return in.fail("cannot allocate VOX cells");
    if (!in.bytes(cells.get(), volume) || !in.bytes(out.palette, sizeof(out.palette))) return false;
    for (auto& rgb : out.palette)
        for (auto& component : rgb) component = static_cast<unsigned char>(component << 2);
    out.sizex = dims[0];
    out.sizey = dims[1];
    out.sizez = dims[2];
    out.data = cells.release();
    return true;
}

struct Level {
    int version = 0;
    char name[32]{}, author[32]{};
    std::uint32_t width = 0, height = 0, skybox = 0;
    std::int32_t flags[16]{};
    std::unique_ptr<std::int32_t, Free> tiles;
    std::uint32_t entities = 0;
    std::uint32_t checksum = 0;
};

// Payload words between sprite and location. Keep the same dispatch as loadMap
// so a truncated record can be rejected before destroying the live map.
inline int payloadWords(int version, int sprite, int type) {
    if (version == 1) return 0;
    switch (type) {
        case 0: return 0;
        case 1: return 1 + 32 + 25 + (version >= 22 ? 112 : 96) + 32; // sex, name, stats, items, flags
        case 2: return 4 + (version >= 29); // chest, binary64 yaw
        case 3: return 5 + (version >= 22);
        case 4: return 6 + (version >= 29);
        case 5: case 8: case 11: case 14: return 5;
        case 6: case 33: return 1;
        case 7: return version >= 24 ? 3 : 0;
        case 9: return 3;
        case 10: return version >= 28 ? 4 : 1;
        case 12: return sprite == 60 && version < 25 ? 0 : 1;
        case 13: return version < 25 ? 3 : 57 + (version >= 32);
        case 15: return 7 + (version >= 30);
        case 16: return 60;
        case 17: return 5 + (version >= 29);
        case 18: return 14;
        case 19: return version >= 25 ? 3 : 0;
        case 20: return 16;
        case 21: return version >= 26 ? 3 : 0;
        case 22: case 23: return version >= 26 ? 1 : 0;
        case 24: case 26: case 31: return 2;
        case 25: return version >= 27 ? 4 : 2;
        case 27: return 11;
        case 28: return 6;
        case 29: return version >= 29 ? 1 : 0;
        case 30: return version >= 31 ? 6 : 3;
        case 32: return 4;
        default: return -1;
    }
}

template<class Source, class Classify>
bool readLevel(Reader<Source>& in, Level& out, std::uint32_t numTiles,
               std::uint32_t numSprites, Classify classify) {
    constexpr const char* signatures[] = {
        "BARONY LMPV2.0", "BARONY LMPV2.1", "BARONY LMPV2.2", "BARONY LMPV2.3",
        "BARONY LMPV2.4", "BARONY LMPV2.5", "BARONY LMPV2.6", "BARONY LMPV2.7",
        "BARONY LMPV2.8", "BARONY LMPV2.9", "BARONY LMPV3.0", "BARONY LMPV3.1",
        "BARONY LMPV3.2"
    };
    char magic[14];
    if (!in.bytes(magic, sizeof(magic))) return false;
    out = Level{};
    if (!std::memcmp(magic, "BARONY LMPV", 11)) {
        for (const auto* signature : signatures) {
            if (!std::memcmp(magic, signature, sizeof(magic))) {
                out.version = (signature[11] - '0') * 10 + signature[13] - '0';
                break;
            }
        }
        if (!out.version) return in.fail("unsupported LMP version");
    } else {
        if (std::memcmp(magic, "BARONY", 6)) return in.fail("invalid LMP signature");
        out.version = 1;
        if (!in.seek(6)) return false;
    }
    if (!in.bytes(out.name, sizeof(out.name)) || !in.bytes(out.author, sizeof(out.author)) ||
        !in.read(&out.width, 4, 1) || !in.read(&out.height, 4, 1)) return false;
    if (out.name[31] && !std::memchr(out.name, 0, sizeof(out.name))) return in.fail("unterminated map name");
    if (out.author[31] && !std::memchr(out.author, 0, sizeof(out.author))) return in.fail("unterminated author");
    // src/editor.hpp allows 2000 x 2000 at most. Three layers then fit in
    // signed 32-bit arithmetic, even on targets with 32-bit pointers.
    if (!out.width || !out.height || out.width > 2000 || out.height > 2000)
        return in.fail("invalid map dimensions");
    if (out.version < 21) {
        out.skybox = std::strncmp(out.name, "Hell", 4) == 0 ? 77 : 0;
    } else if (!in.read(&out.skybox, 4, 1)) return false;
    if (out.version >= 23 && !in.read(out.flags, 4, 16)) return false;
    const std::size_t count = out.width * out.height * 3;
    if (in.remaining() < count * 4 + 4) return in.fail("incomplete tile buffer");
    out.tiles.reset(static_cast<std::int32_t*>(std::malloc(count * 4)));
    if (!out.tiles) return in.fail("cannot allocate map tiles");
    if (!in.read(out.tiles.get(), 4, count) || !in.read(&out.entities, 4, 1)) return false;
    out.checksum = out.width + out.height;
    for (std::size_t i = 0; i < count; ++i) {
        auto tile = static_cast<std::uint32_t>(out.tiles.get()[i]);
        if (tile >= numTiles) return in.fail("tile id out of range");
        out.checksum += tile;
    }
    if (out.entities > in.remaining() / 12) return in.fail("invalid entity count");
    const auto start = in.tell();
    auto next = start;
    for (std::uint32_t i = 0; i < out.entities; ++i) {
        std::int32_t sprite;
        if (!in.seek(next) || !in.read(&sprite, 4, 1)) return false;
        if (static_cast<std::uint32_t>(sprite) >= numSprites) return in.fail("sprite id out of range");
        const int words = payloadWords(out.version, sprite, classify(sprite));
        if (words < 0) return in.fail("unknown entity type");
        const std::size_t bytes = (words + 2) * 4;
        if (bytes > in.remaining()) return in.fail("truncated entity payload or position");
        out.checksum += std::uint32_t(sprite) * i;
        next = in.tell() + bytes;
    }
    if (next != in.tell() + in.remaining()) return in.fail("unexpected trailing map data");
    return in.seek(start);
}

} // namespace barony::assets
