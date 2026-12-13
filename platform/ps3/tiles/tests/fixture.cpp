#include "../surface.hpp"
#include "../../rgba.hpp"
#include <cstdio>
#include <vector>
#ifdef _WIN32
#include <SDL_image.h>
#include <fstream>
#include <sstream>
#include <string>
#endif

using namespace ps3::tiles;
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;

#define CHECK(test) do { if (!(test)) { \
    std::printf("FAIL at %d: %s\n", __LINE__, #test); return false; \
} } while (false)

static bool verifyCorners(int id, const int* expected) {
    for (int corner = 0; corner < 4; ++corner) {
        float u, v;
        encode(id, float(corner & 1), float(corner >> 1), u, v);
        for (int frame = 0; frame < frames; ++frame) {
            selectFrame(frame);
            float tu = u, tv = v;
            resolve(tu, tv);
            const int cell = expected ? expected[frame] : id;
            const int x = cell % columns * side + (corner & 1 ? side - 1 : 0);
            const int y = cell / columns * side + (corner & 2 ? side - 1 : 0);
            CHECK(tu * width == x + 0.5f && tv * height == y + 0.5f);
        }
    }
    return true;
}

static bool synthetic() {
    static_assert(bytes == 2097152);
    const int sequence[frames] = {511, 32, 31, 300, 0, 1, 32, 31};
    CHECK(animations.add(511, sequence, capacity));
    CHECK(!animations.add(511, sequence, capacity - 1));
    CHECK(!animations.add(511, sequence, capacity + 1));
    CHECK(!animations.add(1, sequence, capacity));
    CHECK(verifyCorners(511, sequence));
    for (int i = 0; i < capacity - 1; ++i) {
        CHECK(verifyCorners(i, nullptr));
    }
    animations.clear();
    CHECK(verifyCorners(511, nullptr));

    std::vector<std::uint8_t> atlas(bytes, 0);
    // Deliberately use the opposite byte order and a nontrivial pitch.
    std::uint32_t pixels[16][17]{};
    Surface small(SDL_CreateRGBSurfaceWithFormatFrom(pixels, 16, 16, 32,
        sizeof(pixels[0]), SDL_PIXELFORMAT_ABGR32), &SDL_FreeSurface);
    CHECK(small);
    pixels[15][15] = SDL_MapRGBA(small->format, 13, 57, 173, 99);
    CHECK(!pack(atlas.data(), -1, small.get()));
    CHECK(!pack(atlas.data(), 512, small.get()));
    CHECK(!pack(atlas.data(), 0, nullptr));
    CHECK(pack(atlas.data(), 511, small.get()));
    const std::uint8_t last[] = {13, 57, 173, 99};
    for (int dy : {0, 1}) {
        for (int dx : {0, 1}) {
            CHECK(!std::memcmp(atlas.data() + bytes - 4 - 4 * dx - pitch * dy, last, 4));
        }
    }
    CHECK(atlas[bytes - 12] == 0 && atlas[bytes - 4 - 2 * pitch] == 0);
    small->w = 15;
    CHECK(!pack(atlas.data(), 0, small.get()));
    small->w = 16;
    pixels[15][15] = 0x63ad390du; // makeColor, regardless of declared masks
    ps3::PackedGamePixels packed(*small);
    CHECK(packed.data());
    CHECK(!std::memcmp(static_cast<const Uint8*>(packed.data()) + 255 * 4, last, 4));
    CHECK(pixels[15][15] == 0x63ad390du);
    std::printf("PASS 512 cells, 8 frames, 4 corners, RGBA alpha, pitch, scale, bounds\n");
    return true;
}

#ifdef _WIN32
static bool staged(const std::string& root) {
    std::ifstream files(root + "/images/tiles.txt");
    std::ifstream groups(root + "/images/animated.txt");
    CHECK(files && groups);
    std::vector<std::uint8_t> atlas(bytes, 0);
    std::string line;
    int count = 0, small = 0, animated = 0;
    while (std::getline(files, line)) {
        Surface original(IMG_Load((root + "/" + line).c_str()), &SDL_FreeSurface);
        CHECK(original);
        Surface tile(SDL_ConvertSurfaceFormat(original.get(), SDL_PIXELFORMAT_RGBA32, 0), &SDL_FreeSurface);
        CHECK(tile && pack(atlas.data(), count, tile.get()));
        const int scale = side / tile->w;
        small += scale == 2;
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const auto* src = static_cast<Uint8*>(tile->pixels) + (y / scale) * tile->pitch + (x / scale) * 4;
                const auto* dst = atlas.data() + (count / columns * side + y) * pitch +
                    (count % columns * side + x) * 4;
                CHECK(!std::memcmp(src, dst, 4));
            }
        }
        ++count;
    }
    while (std::getline(groups, line)) {
        std::istringstream stream(line);
        int sequence[frames];
        for (int& id : sequence) {
            CHECK(stream >> id);
        }
        CHECK(animations.add(sequence[0], sequence, count));
        CHECK(verifyCorners(sequence[0], sequence));
        ++animated;
    }
    CHECK(count == 456 && small == 8 && animated == 13);
    std::printf("PASS %d staged tiles, %d scaled, %d animation groups\n", count, small, animated);
    return true;
}
#endif

int main(int argc, char** argv) {
    SDL_SetMainReady();
    if (SDL_Init(0) != 0) return 2;
    bool ok = synthetic();
#ifdef _WIN32
    if (ok && argc > 1) ok = staged(argv[1]);
#endif
    SDL_Quit();
    return ok ? 0 : 1;
}
