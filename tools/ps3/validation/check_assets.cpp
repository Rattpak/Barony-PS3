#include "asset_io.hpp"
#include <cstdio>
#include <vector>

using namespace barony::assets;

namespace {
using Buffer = std::vector<unsigned char>;
struct Memory {
    enum class SeekMode { SET };
    const Buffer& data;
    std::size_t pos = 0;
    std::size_t size() const { return data.size(); }
    int seek(std::ptrdiff_t offset, SeekMode) {
        pos = static_cast<std::size_t>(offset);
        return pos < size() ? 0 : -1;
    }
    std::size_t read(void* dst, std::size_t width, std::size_t n) {
        if (width != 1 || pos > size() || size() - pos < n) return 0;
        std::memcpy(dst, data.data() + pos, n);
        pos += n;
        return n;
    }
};

struct Voxel {
    std::int32_t sizex, sizey, sizez;
    unsigned char* data = nullptr;
    unsigned char palette[256][3];
    ~Voxel() { std::free(data); }
};

void word(Buffer& b, std::uint32_t n) {
    for (int i = 0; i < 32; i += 8) b.push_back(static_cast<unsigned char>(n >> i));
}

bool slabTest() {
    Buffer b;
    word(b, 2); word(b, 1); word(b, 1);
    b.insert(b.end(), {42, 255, 63, 1, 2});
    b.resize(782);
    auto valid = [](const Buffer& bytes, Voxel& v) {
        Memory src{bytes};
        Reader<Memory> in(src);
        return readSlab(in, v);
    };
    Voxel model;
    if (!valid(b, model) || model.sizex != 2 || model.sizey != 1 || model.sizez != 1 ||
        model.data[0] != 42 || model.data[1] != 255 || model.palette[0][0] != 252 ||
        model.palette[0][1] != 4 || model.palette[0][2] != 8) return false;
    Voxel invalid;
    Buffer magic(b);
    std::memcpy(magic.data(), "VOX ", 4);
    if (valid(magic, invalid)) return false;
    std::memset(magic.data(), 0, 4);
    if (valid(magic, invalid)) return false;
    std::memset(magic.data(), 0x7f, 12);
    if (valid(magic, invalid)) return false;
    do {
        b.pop_back();
        if (valid(b, invalid)) return false;
    } while (!b.empty());
    return true;
}

Buffer levelData(int version) {
    Buffer b{'B','A','R','O','N','Y'};
    if (version > 1) {
        b.insert(b.end(), {' ', 'L', 'M', 'P', 'V'});
        b.push_back(static_cast<unsigned char>('0' + version / 10));
        b.push_back('.');
        b.push_back(static_cast<unsigned char>('0' + version % 10));
    }
    b.insert(b.end(), {'H', 'e', 'l', 'l'});
    b.resize(b.size() + 60);
    word(b, 2); word(b, 1);
    if (version >= 21) word(b, 0x01020304);
    if (version >= 23) {
        word(b, 0xff000123);
        b.resize(b.size() + 15 * 4);
    }
    for (auto n : {0, 1, 0, 337, 0, 0}) word(b, n);
    word(b, 2); // two entities
    word(b, 254); word(b, 1); word(b, 2);
    word(b, 21); // chest
    if (version > 1) {
        word(b, 0); word(b, 0x3ff80000); // binary64 1.5
        word(b, 3); word(b, 0);
        if (version >= 29) word(b, 8);
    }
    word(b, 0x12345678); word(b, 0xfffffff2);
    return b;
}

bool levelTest(int version) {
    auto classify = [](int sprite) { return sprite == 21 ? 2 : 0; };
    auto b = levelData(version);
    Memory src{b};
    Reader<Memory> in(src);
    Level level;
    if (!readLevel(in, level, 456, 304, classify) || level.version != version ||
        level.entities != 2 || level.checksum != 362 || level.tiles.get()[3] != 337 ||
        level.skybox != (version < 21 ? 77u : 0x01020304u) ||
        std::uint32_t(level.flags[0]) != (version < 23 ? 0u : 0xff000123u)) return false;
    std::int32_t fields[4]{};
    if (!in.read(fields, 4, 4) || fields[0] != 254 || fields[3] != 21) return false;
    if (version != 1) {
        double yaw = 0;
        if (!in.yaw(yaw) || yaw != 1.5 || !in.read(fields, 4, 2 + (version >= 29))) return false;
    }
    if (!in.read(fields, 4, 2) || fields[0] != 0x12345678 || fields[1] != -14 || in.remaining())
        return false;
    auto invalid = [&](const Buffer& data, unsigned tiles, unsigned sprites) {
        Memory stream{data};
        Reader<Memory> reader(stream);
        Level bad;
        return !readLevel(reader, bad, tiles, sprites, classify) && reader.error;
    };
    if (!invalid(b, 337, 304) || !invalid(b, 456, 254) || !invalid(levelData(33), 456, 304))
        return false;
    Buffer malformed(b);
    std::memset(malformed.data() + (version == 1 ? 70 : 78), 255, 8);
    if (!invalid(malformed, 456, 304)) return false;
    do {
        b.pop_back();
        if (!invalid(b, 456, 304)) return false;
    } while (!b.empty());
    return true;
}

#ifdef BARONY_CHECK_INSTALLED
// Input rows are generated from the checkout's enum and checksum tables.
bool installed(const char* root) {
    char line[1024];
    int classes[1024]{};
    unsigned tiles = 0, sprites = 0, models = 0, maps = 0, entities = 0;
    while (std::fgets(line, sizeof(line), stdin)) {
        if (line[0] == 'C') {
            if (std::sscanf(line, "C %u %u", &tiles, &sprites) != 2 || sprites > 1024) return false;
            continue;
        }
        if (line[0] == 'T') {
            unsigned sprite;
            int kind;
            if (std::sscanf(line, "T %u %d", &sprite, &kind) != 2 || sprite >= sprites) return false;
            classes[sprite] = kind;
            continue;
        }
        char name[512]{};
        int expected = 0;
        if (std::sscanf(line + 1, "%d %511[^\n\r]", &expected, name) != 2 ||
            (std::strncmp(name, "maps/", 5) && std::strncmp(name, "models/", 7)) ||
            std::strstr(name, "..") || std::strpbrk(name, ":\\")) return false;
        char path[2048];
        int n = std::snprintf(path, sizeof(path), "%s/%s", root, name);
        if (n <= 0 || static_cast<std::size_t>(n) >= sizeof(path)) return false;
        std::unique_ptr<std::FILE, decltype(&std::fclose)> file(std::fopen(path, "rb"), std::fclose);
        if (!file) return false;
        Buffer data;
        unsigned char chunk[8192];
        while (auto got = std::fread(chunk, 1, sizeof(chunk), file.get()))
            data.insert(data.end(), chunk, chunk + got);
        if (std::ferror(file.get())) return false;
        Memory src{data};
        Reader<Memory> input(src);
        if (line[0] == 'M') {
            Level level;
            if (!readLevel(input, level, tiles, sprites, [&](int id) { return classes[id]; }) ||
                (expected != -1 && level.checksum != static_cast<std::uint32_t>(expected))) {
                std::fprintf(stderr, "%s %s at %zu\n", name, input.error ? input.error : "map checksum", input.tell());
                return false;
            }
            ++maps;
            entities += level.entities;
        } else if (line[0] == 'V') {
            Voxel model;
            if (!readSlab(input, model)) {
                std::fprintf(stderr, "%s %s at %zu\n", name, input.error, input.tell());
                return false;
            }
            ++models;
        } else return false;
    }
    std::printf("maps=%u entities=%u model_slots=%u\n", maps, entities, models);
    return !std::ferror(stdin) && maps && models;
}
#endif
}

int main(int argc, char** argv) {
    if (!slabTest()) return 1;
    for (int v = 1; v <= 32; v = v == 1 ? 20 : v + 1) {
        if (!levelTest(v)) {
            std::fprintf(stderr, "FAIL LMP %d\n", v);
            return 1;
        }
    }
#ifdef BARONY_CHECK_INSTALLED
    if (argc == 2 && !installed(argv[1])) return 1;
#else
    (void)argc;
    (void)argv;
#endif
    std::puts("PASS Slab VOX, LMP 1 + 2.0..3.2, dimensions, IDs, palette, yaw, truncation");
    return 0;
}
