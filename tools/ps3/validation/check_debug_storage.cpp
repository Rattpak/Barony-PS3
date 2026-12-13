// Run in a new test directory with an empty profile subdirectory.
#include "profile.hpp"
#include "slots.hpp"
#include <cstdio>
#include <cstring>
#include <string>

using namespace barony::storage;
#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL debug storage line=%d\n", __LINE__); return 1; } } while (0)
int main(int argc, char** argv) {
    CHECK(argc == 2 && std::strcmp(profileRoot(), "profile") == 0);
    const std::string phase = argv[1];
    const auto config = "profile/config/config.json";
    const auto tutorial = "profile/savegames/tutorial_scores.json";
    const auto game = "profile/savegames/savegame0.baronysave";
    const Bytes score(853, 'S'), settings(89589, 'C'), slot(15303, 'G');
    Bytes value;
    std::time_t stamp = 0;
    auto scanMenu = [] {
        unsigned count = 0;
        for (int i = 0; i < 200; ++i) {
            const auto path = std::string("profile/savegames/savegame") + std::to_string(i % 100)
                + (i >= 100 ? "_mp" : "") + ".baronysave";
            if (mayContainSave(path.c_str())) ++count;
        }
        return count;
    };
    if (phase == "create") {
        CHECK(scanMenu() == 0);
        CHECK(!exists(config) && !exists(tutorial) && !exists(game));
        CHECK(write(tutorial, score, 10) == Result::ok);
        CHECK(write(config, settings, 20) == Result::ok);
        CHECK(write(game, slot, 30) == Result::ok);
        CHECK(scanMenu() == 1);
    } else if (phase == "resume") {
        CHECK(scanMenu() == 1);
        CHECK(read(tutorial, value, stamp) == Result::ok && value == score && stamp == 10);
        CHECK(read(config, value, stamp) == Result::ok && value == settings && stamp == 20);
        CHECK(read(game, value, stamp) == Result::ok && value == slot && stamp == 30);
        CHECK(write(game, score, 40) == Result::ok);
        CHECK(read(game, value, stamp) == Result::ok && value == score && stamp == 40);
        auto* interrupted = std::fopen("profile/P000B.BIN", "wb");
        CHECK(interrupted && std::fwrite("BNY1", 1, 4, interrupted) == 4);
        CHECK(std::fclose(interrupted) == 0);
    } else if (phase == "recover") {
        CHECK(scanMenu() == 1);
        CHECK(read(game, value, stamp) == Result::ok && value == slot && stamp == 30);
        CHECK(erase(game) == Result::ok);
        CHECK(scanMenu() == 0);
    } else if (phase == "death") {
        CHECK(!exists(game));
        CHECK(scanMenu() == 0);
        CHECK(read(config, value, stamp) == Result::ok && value == settings && stamp == 20);
        CHECK(read(tutorial, value, stamp) == Result::ok && value == score && stamp == 10);
    } else return 1;
    std::printf("PASS debug storage %s\n", phase.c_str());
    return 0;
}
