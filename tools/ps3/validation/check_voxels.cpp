#include "asset_io.hpp"
#include "voxel_mesh.hpp"
#include <cstdio>
#include <cstring>
#ifdef BARONY_CHECK_INSTALLED
#include <string>
#endif

using namespace barony::voxels;

namespace {
struct Model {
    int sizex = 1, sizey = 1, sizez = 1;
    unsigned char* data = nullptr;
    unsigned char palette[256][3]{};
};

bool fixtures() {
    if (!store.reset(3)) return false;
    Model v;
    v.palette[0][0] = 255;
    v.palette[1][1] = 255;
    unsigned char cells[] = {0, 0};
    v.data = cells;
    if (!store.put(1, v)) return false;
    auto vao = modelVao(1);
    auto view = lookup(vao);
    if (view.vertexCount() != 36 || lookup(0).data || lookup(modelVao(3)).data) return false;
    auto first = view.vertex(0);
    if (first.x != .5f || first.y != 1.5f || first.z != -.5f ||
        first.r != 1.f || first.g != 0.f || first.b != 0.f) return false;
    for (unsigned i = 0; i < view.vertexCount(); i += 3) {
        auto a = view.vertex(i), b = view.vertex(i + 1), c = view.vertex(i + 2);
        const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
        const float s = c.x - a.x, t = c.y - a.y, u = c.z - a.z;
        if (y*u - z*t != a.nx || z*s - x*u != a.ny || x*t - y*s != a.nz) return false;
    }
    v.sizex = 2;
    if (!store.put(2, v) || store.get(2).count != 6) return false;
    cells[1] = 1;
    if (!store.put(2, v) || store.get(2).count != 10) return false;
    cells[0] = 255;
    if (!store.put(2, v) || store.get(2).count != 6) return false;
    const auto before = store.get(2).data;
    v.sizex = 32766;
    if (store.put(2, v) || store.get(2).data != before || store.stats().loaded != 2) return false;
    v.sizex = 2;
    cells[1] = 255;
    if (!store.put(2, v) || store.get(2).vertexCount()) return false;
    v.data = static_cast<unsigned char*>(std::calloc(2, 1));
    if (!v.data || !store.consume(2, v) || v.data || !store.consume(2, v)) return false;
    store.finishBatch();
    if (store.get(2).vertexCount() != 36 || store.stats().peak > Store::budget) return false;
    return store.reset(0) && !lookup(vao).data;
}

#ifdef BARONY_CHECK_INSTALLED
// Only used on the workstation. Compare every emitted vertex to a private
// Win64 model cache without importing it into the target or retaining faces.
struct Source {
    std::FILE* file;
    std::size_t size() const {
        std::fseek(file, 0, SEEK_END);
        auto n = std::ftell(file);
        std::rewind(file);
        return static_cast<std::size_t>(n);
    }
    std::size_t read(void* dst, std::size_t width, std::size_t n) {
        return std::fread(dst, width, n, file);
    }
};
struct DesktopFace {
    double p[3][3], normal[3];
    unsigned char r,g,b;
};
static_assert(sizeof(DesktopFace) == 104);

bool compare(const std::string& folder) {
    using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
    auto open = [](const std::string& name) { return File(std::fopen(name.c_str(), "rb"), std::fclose); };
    const std::string root = "out/ps3/host/content/";
    auto cache = open(root + folder + "models.cache");
    auto list = open(root + "models/models.txt");
    if (!cache || !list) return false;
    char header[12];
    if (std::fread(header, 1, 12, cache.get()) != 12 || std::memcmp(header, "BARONYv5.0.2", 12))
        return false;
    char name[128];
    unsigned count = 0;
    while (std::fgets(name, sizeof(name), list.get())) ++count;
    std::rewind(list.get());
    if (!count || !store.reset(count)) return false;
    unsigned faces = 0, largest = 0, maxCells = 0, totalCells = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (!std::fgets(name, sizeof(name), list.get())) return false;
        name[std::strcspn(name, "\r\n")] = 0;
        if (std::strncmp(name,"models/",7) || std::strstr(name, "..") || std::strpbrk(name, ":\\")) return false;
        auto file = open(root + folder + name);
        if (!file) file = open(root + name);
        if (!file) return false;
        Source source{file.get()};
        barony::assets::Reader<Source> reader(source);
        Model model;
        if (!barony::assets::readSlab(reader, model)) return false;
        auto cells = static_cast<unsigned>(model.sizex * model.sizey * model.sizez);
        maxCells = std::max(maxCells, cells);
        totalCells += cells;
        if (!store.consume(i, model) || model.data) return false;
        auto view = lookup(modelVao(i));
        std::uint64_t expected;
        if (std::fread(&expected, sizeof(expected), 1, cache.get()) != 1) return false;
        if (expected != view.vertexCount() / 3) {
            std::fprintf(stderr, "model %u expected %llu faces, observed %u\n", i,
                         static_cast<unsigned long long>(expected), view.vertexCount()/3);
            return false;
        }
        largest = std::max(largest, static_cast<unsigned>(expected));
        faces += static_cast<unsigned>(expected);
        for (unsigned j = 0; j < expected; ++j) {
            DesktopFace f;
            if (std::fread(&f, sizeof(f), 1, cache.get()) != 1) return false;
            for (unsigned k = 0; k < 3; ++k) {
                const auto v = view.vertex(j * 3 + k);
                if (v.x != f.p[k][0] || v.y != -f.p[k][2] || v.z != f.p[k][1] ||
                    v.nx != f.normal[0] || v.ny != -f.normal[2] || v.nz != f.normal[1] ||
                    v.r != f.r / 255.f || v.g != f.g / 255.f || v.b != f.b / 255.f) {
                    std::fprintf(stderr, "model %u face %u vertex %u differs\n", i, j, k);
                    return false;
                }
            }
        }
    }
    if (std::fgetc(cache.get()) != EOF || !std::feof(cache.get())) return false;
    const auto usage = store.stats();
    std::printf("PASS %s slots=%u faces=%u max_faces=%u cells=%u max_cells=%u resident=%zu peak=%zu\n",
                folder.c_str(), usage.loaded, faces, largest, totalCells, maxCells, usage.resident, usage.peak);
    return store.reset(0);
}
#endif
}

int main(int argc, char** argv) {
    if (!fixtures()) {
        std::puts("FAIL synthetic voxel meshes");
        return 1;
    }
    std::puts("PASS synthetic voxel meshes");
#ifdef BARONY_CHECK_INSTALLED
    if (argc == 2 && !std::strcmp(argv[1], "--staged")) {
        if (!compare("themes/merry/") || !compare("themes/scarony/")) return 1;
    }
#else
    (void)argc;
    (void)argv;
#endif
    return 0;
}
