// Optional host test using an owner's prepared data. Reads only, no PCM output.
#include "../clip.hpp"
#include "../../content/index.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <fstream>
#include <string>

using namespace barony;

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    content::Root root;
    std::string error;
    assert(root.configure(argv[1], error));
    const std::string directory = root.path() + "/";
    const std::string file = directory + "Barony.manifest";
    content::File manifest(std::fopen(file.c_str(), "rb"));
    content::Result result;
    assert(manifest && content::loadIndex(root, manifest.get(),
        "8fc5a10016394304e07e7aac1f54c5fccc161e6f9a59c4788c1776fcfa3808fc", result));
    auto check = [&](const std::string& name, const char* theme, const char* expected) {
        audio::Decoder decoder;
        audio::Clip clip{name.c_str(), theme};
        const auto prefix = clip.open(directory.c_str(), decoder);
        assert(prefix && std::strcmp(prefix, expected) == 0);
        std::array<float, 4096> samples{};
        unsigned frames = decoder.read(samples.data(), samples.size()/2, false);
        assert(frames > 0);
        for (unsigned i = 0; i < frames*2; ++i) assert(std::isfinite(samples[i]));
    };
    for (const auto theme : {"themes/merry/", "themes/scarony/"}) {
        unsigned music=0, sounds=0;
        std::ifstream rows(file);
        std::string line;
        while (std::getline(rows, line)) {
            const auto at = line.find(theme);
            if (at == std::string::npos || line.substr(line.size()-4) != ".ogg") continue;
            const std::string name = line.substr(at + std::strlen(theme));
            check(name, theme, theme);
            if (name.find("music/") == 0) ++music;
            else if (name.find("sound/") == 0) ++sounds;
        }
        assert(std::strstr(theme, "merry") ? (music == 43 && sounds == 34) : (music == 34 && sounds == 38));
        for (auto name : {"music/splash.ogg", "music/tutorial.ogg", "sound/Death.ogg",
                          "sound/ui/StoryMusicV3.ogg"}) check(name, theme, "");
        std::printf("PASS %s %u music, %u sounds, 4 base fallbacks\n", theme, music, sounds);
    }
    for (auto name : {"music/intro.ogg", "music/mines01.ogg", "sound/LeatherSteps-01.ogg"})
        check(name, "", "");
    std::puts("PASS theme disabled");
}
