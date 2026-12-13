#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <utility>

namespace barony::voxels {

// Model VAOs are tags understood by the PPU draw bridge. Ordinary GL handles
// and the desktop model cache never refer to this storage.
inline constexpr std::uint32_t modelTag = 0xb3000000u;
inline constexpr bool isModelVao(std::uint32_t vao) { return (vao & 0xff000000u) == modelTag; }
inline constexpr std::uint32_t modelVao(std::uint32_t slot) { return modelTag | slot; }

struct Vertex {
    float x, y, z, r, g, b, nx, ny, nz;
};

// Opposite corners in render space (x, -z, y) at half-voxel precision.
struct Quad {
    std::int16_t a[3], b[3];
    std::uint8_t red, green, blue, side;
};
static_assert(sizeof(Quad) == 16);

struct View {
    const Quad* data = nullptr;
    std::uint32_t count = 0;
    std::uint32_t vertexCount() const { return 6 * count; }
    Vertex vertex(std::uint32_t index) const {
        if (index >= vertexCount()) return {};
        // Same order as generatePolyModels, including the shared diagonal.
        constexpr unsigned char order[] = {0, 2, 3, 0, 1, 2};
        constexpr signed char normals[][3] = {
            {1,0,0}, {-1,0,0}, {0,0,1}, {0,0,-1}, {0,-1,0}, {0,1,0}
        };
        const auto& q = data[index / 6];
        const auto corner = order[index % 6];
        const auto* n = normals[q.side];
        const bool along = corner == 1 || corner == 2;
        const bool row = corner == 2 || corner == 3;
        const bool xFace = q.side < 2;
        return {
            ((xFace ? row : along) ? q.b[0] : q.a[0]) * 0.5f,
            (row ? q.b[1] : q.a[1]) * 0.5f,
            ((xFace ? along : row) ? q.b[2] : q.a[2]) * 0.5f,
            q.red / 255.f, q.green / 255.f, q.blue / 255.f,
            float(n[0]), float(n[1]), float(n[2])
        };
    }
};

// Six ordered sweeps use the same run and merge rules as the desktop.
// Indexing the last rectangle by its starting column avoids a list scan per
// merge. A preceding rectangle can only grow into the next adjacent row.
class Builder {
    static constexpr unsigned capacity = 1u << 16; // existing cache limit of 2^17 triangles
    std::unique_ptr<Quad[]> quads;
    std::unique_ptr<unsigned[]> previous;
    unsigned columns = 0;
    unsigned used = 0;
public:
    std::size_t bytes() const { return (quads ? capacity * sizeof(Quad) : 0) + columns * sizeof(unsigned); }
    template<class Voxel> bool build(const Voxel& v) {
        const int dim[] = {v.sizex, v.sizey, v.sizez};
        if (!v.data || dim[0] < 1 || dim[1] < 1 || dim[2] < 1 ||
            std::max({dim[0], dim[1], dim[2]}) > 32765 ||
            std::uint64_t(dim[0]) * dim[1] * dim[2] > INT32_MAX) return false;
        const int stride[] = {dim[1] * dim[2], dim[2], 1};
        unsigned width = static_cast<unsigned>(std::max(dim[0], dim[1]));
        if (!quads) quads.reset(new(std::nothrow) Quad[capacity]);
        if (columns < width) {
            previous.reset(new(std::nothrow) unsigned[width]);
            columns = previous ? width : 0;
        }
        if (!quads || !previous) return false;
        used = 0;
        for (int side = 0; side < 6; ++side) {
            const int plane = side / 2;
            const int row = plane == 2 ? 1 : 2;
            const int col = plane == 0 ? 1 : 0;
            const bool positive = !(side & 1);
            const bool reverse = side == 1 || side == 2 || side == 5;
            const int renderRow = row == 1 ? 2 : 1;
            for (int slice = 0; slice < dim[plane]; ++slice) {
                std::fill_n(previous.get(), dim[col], capacity);
                const int p = positive ? dim[plane] - 1 - slice : slice;
                const int neighbour = positive ? stride[plane] : -stride[plane];
                for (int r = 0; r < dim[row]; ++r) {
                    const int offset = p * stride[plane] + r * stride[row];
                    const auto visible = [&](int c) -> int {
                        const int i = offset + c * stride[col];
                        return slice && v.data[i + neighbour] != 255 ? 255 : v.data[i];
                    };
                    for (int c = 0; c < dim[col];) {
                        const int begin = c;
                        const int color = visible(c++);
                        if (color == 255) continue;
                        while (c < dim[col] && visible(c) == color) ++c;
                        int a[3], b[3];
                        a[plane] = b[plane] = 2 * (p + positive) - dim[plane];
                        a[col] = 2 * begin - dim[col];
                        b[col] = 2 * c - dim[col];
                        a[row] = 2 * (r + reverse) - dim[row];
                        b[row] = 2 * (r + !reverse) - dim[row];
                        auto rgb = v.palette[color];
                        Quad q{{std::int16_t(a[0]), std::int16_t(2 - a[2]), std::int16_t(a[1])},
                               {std::int16_t(b[0]), std::int16_t(2 - b[2]), std::int16_t(b[1])},
                               rgb[0], rgb[1], rgb[2], std::uint8_t(side)};
                        auto& prior = previous[begin];
                        if (prior < used) {
                            auto& last = quads[prior];
                            auto& edge = reverse ? last.a[renderRow] : last.b[renderRow];
                            const auto shared = reverse ? q.b[renderRow] : q.a[renderRow];
                            const int span = col == 1 ? 2 : 0;
                            if (edge == shared && last.b[span] == q.b[span] &&
                                last.red == q.red && last.green == q.green && last.blue == q.blue) {
                                edge = reverse ? q.a[renderRow] : q.b[renderRow];
                                continue;
                            }
                        }
                        if (used == capacity) return false;
                        prior = used;
                        quads[used++] = q;
                    }
                }
            }
        }
        return true;
    }
    View view() const { return {quads.get(), used}; }
};

struct Stats {
    std::size_t resident = 0;
    std::size_t peak = 0;
    unsigned loaded = 0;
};

class Store {
    struct Slot {
        std::unique_ptr<Quad[]> quads;
        std::uint32_t count = 0;
        bool loaded = false;
    };
    std::unique_ptr<Slot[]> slots;
    std::uint32_t size = 0;
    Builder builder;
    Stats usage;
    std::uint32_t generation = 0;
public:
    // 17.47 MiB measured for the December set. Reserve headroom for reloads
    // and the 1 MiB scratch block. No PC triangle arrays or float VBOs.
    static constexpr std::size_t budget = 24u << 20;
    bool reset(std::uint32_t count) {
        ++generation;
        slots.reset();
        size = 0;
        builder = {};
        usage = {};
        if (!count) return true;
        if (count > 0x01000000u || count > budget / sizeof(Slot)) return false;
        slots.reset(new(std::nothrow) Slot[count]);
        if (!slots) return false;
        size = count;
        usage.peak = usage.resident = count * sizeof(Slot);
        return true;
    }
    template<class Voxel> bool put(std::uint32_t slot, const Voxel& v) {
        if (slot >= size || !builder.build(v)) return false;
        const auto view = builder.view();
        const auto bytes = sizeof(Quad) * view.count;
        const auto peak = usage.resident + builder.bytes() + bytes;
        if (peak > budget) return false;
        std::unique_ptr<Quad[]> packed;
        if (view.count) {
            packed.reset(new(std::nothrow) Quad[view.count]);
            if (!packed) return false;
            std::copy_n(view.data, view.count, packed.get());
        }
        auto& entry = slots[slot];
        usage.peak = std::max(usage.peak, peak);
        usage.resident -= sizeof(Quad) * entry.count;
        usage.resident += bytes;
        if (!entry.loaded) ++usage.loaded;
        entry.loaded = true;
        entry.quads = std::move(packed);
        entry.count = view.count;
        ++generation;
        return true;
    }
    template<class Voxel> bool consume(std::uint32_t slot, Voxel& v) {
        if (!v.data) return loaded(slot);
        if (!put(slot, v)) return false;
        std::free(v.data);
        v.data = nullptr;
        return true;
    }
    void finishBatch() { builder = {}; }
    bool loaded(std::uint32_t slot) const { return slot < size && slots[slot].loaded; }
    View get(std::uint32_t slot) const {
        if (!loaded(slot)) return {};
        return {slots[slot].quads.get(), slots[slot].count};
    }
    Stats stats() const { return usage; }
    // Reuploads can reuse both the same allocation and the same quad count.
    std::uint32_t revision() const { return generation; }
};

// Loading and rendering are serialized on the PPU. A view is borrowed until
// its slot is replaced. Cached geometry is tagged with the store revision.
inline Store store;
inline View lookup(std::uint32_t vao) {
    return isModelVao(vao) ? store.get(vao & 0xffffffu) : View{};
}

} // namespace barony::voxels
