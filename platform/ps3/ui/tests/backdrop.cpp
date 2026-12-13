// Host: c++ -std=c++17 backdrop.cpp $(pkg-config --cflags --libs libpng SDL2_image)
// Pass the game's images/ui/LoadingScreen directory. Never modify the assets.
#include "../backdrop.hpp"
#define SDL_MAIN_HANDLED
#include <SDL_image.h>
#include <cstring>
#include <cstdlib>
#include <string>

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "FAIL line %d\n", __LINE__); std::abort(); } } while (0)

using B = barony::ui::Backdrop;

static void compare(const std::string& path) {
    auto* source = IMG_Load(path.c_str());
    CHECK(source);
    auto* ref = SDL_ConvertSurfaceFormat(source, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(source);
    CHECK(ref && ref->w == B::width && ref->h == B::height);
    auto* file = std::fopen(path.c_str(), "rb");
    CHECK(file);
    int next = 0;
    CHECK(B::decode(file, [&](int y, const unsigned char* pixels) {
        CHECK(y == next && y + B::rows <= ref->h);
        for (int i = 0; i < B::rows; ++i) {
            auto* row = static_cast<unsigned char*>(ref->pixels) + (y + i) * ref->pitch;
            CHECK(std::memcmp(row, pixels + i * B::stride, B::stride) == 0);
        }
        next += B::rows;
        return true;
    }));
    CHECK(next == B::height);
    SDL_FreeSurface(ref);

    // Stop immediately if the device refuses a strip, even halfway through.
    std::rewind(file);
    int writes = 0;
    constexpr int halfway = B::height / B::rows / 2;
    CHECK(!B::decode(file, [&](int, const unsigned char*) { return ++writes < halfway; }));
    CHECK(writes == halfway);
    std::fclose(file);
    std::printf("%s matches SDL in %d strips\n", path.c_str(), next / B::rows);
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string dir = std::string(argv[1]) + "/";
    for (int id : {0, 1, 2, 4}) compare(dir + "backdrop" + std::to_string(id) + ".png");

    int unexpected = 0;
    auto noWrite = [&](int, const unsigned char*) { ++unexpected; return false; };
    CHECK(!B::decode(nullptr, noWrite));
    for (auto name : {"boulder0.png", "backdrop_loading.png"}) {
        auto* other = std::fopen((dir + name).c_str(), "rb");
        CHECK(other && !B::decode(other, noWrite));
        std::fclose(other);
    }
    CHECK(!unexpected);

    // Truncate a temporary copy in the middle of its compressed data.
    auto* input = std::fopen((dir + "backdrop4.png").c_str(), "rb");
    auto* partial = std::tmpfile();
    CHECK(input && partial && !std::fseek(input, 0, SEEK_END));
    long remaining = std::ftell(input) / 2;
    CHECK(remaining > 0);
    std::rewind(input);
    while (remaining--) CHECK(std::fputc(std::fgetc(input), partial) != EOF);
    std::fclose(input);
    std::rewind(partial);
    int writes = 0;
    CHECK(!B::decode(partial, [&](int, const unsigned char*) { ++writes; return true; }));
    CHECK(writes > 0 && writes < B::height / B::rows);
    std::fclose(partial);
    std::printf("Rejected incomplete PNG after %d strips\n", writes);
}
