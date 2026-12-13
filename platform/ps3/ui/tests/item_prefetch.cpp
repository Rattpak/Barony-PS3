// Offline: c++ -std=c++17 -pthread item_prefetch.cpp
// With BARONY_TEST_PNG and SDL2_image, pass private item PNGs on the command line.
#include "../item_prefetch.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#ifdef BARONY_TEST_PNG
#define SDL_MAIN_HANDLED
#include <SDL_image.h>
#endif

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "FAIL line %d\n", __LINE__); std::abort(); } } while (0)

struct Reader {
    std::thread thread;
    static inline std::atomic<bool> blocked{false}, waiting{false}, ended{false};
    static inline unsigned joins = 0;
    static inline bool fail = false;
    bool launch(void (*fn)(void*), void* ctx, unsigned) {
        ended = false;
        if (fail) return false;
        thread = std::thread(fn, ctx);
        return true;
    }
    bool join() { thread.join(); ++joins; return true; }
    static void exitWorker() { ended = true; }
    static bool read(const char* name, void* dest, unsigned size) {
        if (!std::strcmp(name, "slow")) {
            waiting = true;
            while (blocked) std::this_thread::yield();
        }
        if (!std::strcmp(name, "short")) return false;
        if (!std::strcmp(name, "unread")) std::abort();
#ifdef BARONY_TEST_PNG
        if (std::strstr(name, ".png")) {
            auto* file = std::fopen(name, "rb");
            CHECK(file && std::fread(dest, 1, size, file) == size);
            return !std::fclose(file);
        }
#endif
        std::memset(dest, int(name[0]), size);
        return true;
    }
};

static void waitUntil(const std::atomic<bool>& flag) {
    const auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!flag) {
        CHECK(std::chrono::steady_clock::now() < timeout);
        std::this_thread::yield();
    }
}

int main(int argc, char** argv) {
    using Cache = barony::ui::ItemPrefetch<Reader>;
    static Cache cache;
    static_assert(sizeof(cache) + Cache::stackSize <= 384 * 1024);
    CHECK(cache.begin({1, 2, false}));
    CHECK(!cache.add("", 1) && !cache.add("empty", 0) && !cache.add("large", Cache::capacity + 1));
    CHECK(!cache.add(std::string(256, 'x').c_str(), 1));
    CHECK(cache.add("exact", Cache::capacity) && cache.full() && !cache.add("over", 1));
    CHECK(cache.begin({1, 2, true}));
    for (unsigned i = 0; i < Cache::maxKeys; ++i)
        CHECK(cache.add(std::to_string(i).c_str(), 1));
    CHECK(cache.full() && !cache.add("extra", 1));
    static barony::ui::ItemPrefetch<Reader, 96, 512 * 1024> hud;
    static_assert(sizeof(hud) + hud.stackSize <= 608 * 1024);
    CHECK(hud.begin({0, 0, false}));
    for (const char* path : barony::ui::hudPanels)
        CHECK(hud.add(path, 1));
    for (unsigned i = 0; i < 36; ++i)
        CHECK(hud.add(std::to_string(i).c_str(), 1));
    hud.start();
    waitUntil(Reader::ended);
    CHECK(!hud.begin({0, 0, false}));
    for (const char* path : barony::ui::hudPanels)
        CHECK(hud.find(path).size == 1);
    hud.shutdown();
    CHECK(Reader::joins == 1);
    Reader::joins = 0;

    CHECK(cache.begin({2, 2, true}));
    CHECK(cache.add("ready", 7) && !cache.add("ready", 7));
    CHECK(cache.add("short", 5) && cache.add("slow", 8) && cache.add("unread", 16));
    Reader::blocked = true;
    cache.start();
    waitUntil(Reader::waiting);
    const auto first = cache.find("ready");
    CHECK(first.size == 7 && !std::memcmp(first.data, "rrrrrrr", 7));
    CHECK(!cache.find("slow").data && !cache.find("short").data && !cache.find("theme/ready").data);
    CHECK(!cache.begin({2, 2, true}) && !cache.begin({2, 3, true}));
    CHECK(!Reader::joins && !cache.find("ready").data && !cache.add("extra", 1));
    Reader::blocked = false;
    waitUntil(Reader::ended);
    CHECK(cache.begin({2, 3, true}) && Reader::joins == 1 && !cache.find("slow").data);
    Reader::fail = true;
    CHECK(cache.add("failed", 4));
    cache.start();
    CHECK(!cache.find("failed").data);
    Reader::fail = false;
    cache.shutdown();
    CHECK(Reader::joins == 1);
    std::printf("PASS bytes including stack=%zu keys=%u bounds, partial availability, cancel, restart and failed launch\n",
        sizeof(cache) + Cache::stackSize, Cache::maxKeys);

#ifdef BARONY_TEST_PNG
    CHECK(argc > 1);
    for (int i = 1; i < argc; ++i) {
        CHECK(cache.begin({unsigned(i), 4, false}));
        auto* file = std::fopen(argv[i], "rb");
        CHECK(file && !std::fseek(file, 0, SEEK_END));
        CHECK(cache.add(argv[i], unsigned(std::ftell(file))));
        std::fclose(file);
        cache.start();
        waitUntil(Reader::ended);
        const auto png = cache.find(argv[i]);
        CHECK(png.data && png.size);
        auto* fromFile = IMG_Load(argv[i]);
        auto* fromMem = IMG_Load_RW(SDL_RWFromConstMem(png.data, int(png.size)), 1);
        CHECK(fromFile && fromMem && fromFile->w == fromMem->w && fromFile->h == fromMem->h);
        CHECK(fromFile->format->format == fromMem->format->format && fromFile->pitch == fromMem->pitch);
        CHECK(!std::memcmp(fromFile->pixels, fromMem->pixels, fromFile->pitch * fromFile->h));
        SDL_FreeSurface(fromFile);
        SDL_FreeSurface(fromMem);
    }
    cache.shutdown();
    CHECK(!cache.find(argv[argc - 1]).data);
    std::printf("PASS %d PNG file vs memory decodes\n", argc - 1);
#else
    (void)argc;
    (void)argv;
#endif
}
