// Standalone host test. The index and decoder below never access game data.
#include "../clip.hpp"
#include <cassert>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using barony::audio::Clip;
using barony::audio::Decoder;

namespace {
constexpr char root[] = "/data/";
constexpr char merry[] = "themes/merry/";
constexpr char scarony[] = "themes/scarony/";
constexpr char intro[] = "music/intro.ogg";
constexpr char level[] = "music/mines01.ogg";
constexpr char effect[] = "sound/Gnome1V1.ogg";
std::map<std::string, std::string> files;
std::vector<std::string> lookups, opens;
std::string unreadable;

void check(Clip clip, const char* prefix, const std::vector<std::string>& paths,
           const std::vector<std::string>& attempts) {
    lookups.clear();
    opens.clear();
    Decoder decoder;
    const char* result = clip.open(root, decoder);
    assert(prefix ? result && std::strcmp(result, prefix) == 0 : !result);
    assert(lookups == paths && opens == attempts);
}
}

extern "C" BaronyPath barony_lookup(const char* path, char* resolved, size_t cap, uint32_t*) {
    lookups.emplace_back(path);
    const auto it = files.find(path);
    if (it == files.end() || it->second.size() >= cap) return BARONY_MISSING;
    if (resolved) std::strcpy(resolved, it->second.c_str());
    return BARONY_FILE;
}

Decoder::~Decoder() { close(); }
void Decoder::close() {}
bool Decoder::open(const char* path) {
    opens.emplace_back(path);
    return opens.back() != unreadable;
}

int main() {
    for (const char* name : {intro, level, effect}) {
        const std::string base = std::string(root) + name;
        files[base] = base;
        for (const char* theme : {merry, scarony}) {
            const Clip clip{name, theme};
            assert((clip == Clip{name, theme}));
            assert(!(clip == Clip{name, nullptr}));
            assert(!(clip == Clip{name, theme == merry ? scarony : merry}));
            assert(!(clip == Clip{name == intro ? level : intro, theme}));

            const auto overlay = std::string(root) + theme + name;
            const auto resolved = overlay + ".indexed";
            check(clip, "", {overlay, base}, {base});
            files[overlay] = resolved;
            check(clip, theme, {overlay}, {resolved});
            unreadable = resolved;
            check(clip, "", {overlay, base}, {resolved, base});
            unreadable.clear();
        }
        check({name, nullptr}, "", {base}, {base});
        check({name, ""}, "", {base}, {base});
    }
    check({"missing.ogg", merry}, nullptr, {"/data/themes/merry/missing.ogg", "/data/missing.ogg"}, {});
    std::puts("PASS holiday music and effects, indexed aliases, fallback, disabled and hot theme changes");
}
