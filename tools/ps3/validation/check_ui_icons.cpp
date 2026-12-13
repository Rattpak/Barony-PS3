#include "src/ui/Image.hpp"
#include "platform/ps3/ui/prompt.hpp"
#include <rapidjson/document.h>
#include <fstream>
#include <iterator>
#include <unordered_map>

// This fixture only uploads and reads surfaces, without starting game shaders.
void printlog(const char*, ...) {}
const char* gl_error_string(GLenum code) {
    std::fprintf(stderr, "unexpected GL error %u\n", code);
    std::exit(1);
}

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL UI icons line=%d\n", __LINE__); return 1; } } while (0)
int main(int, char** argv) {
    constexpr auto root = "out/ps3/host/content";
    CHECK(PHYSFS_init(argv[0]) && PHYSFS_mount(root, nullptr, 0));
    std::ifstream in(std::string(root) + "/items/items.json");
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    rapidjson::Document items;
    CHECK(!items.Parse(bytes.c_str()).HasParseError() && items.HasMember("items"));
    SDL_SetMainReady();
    CHECK(SDL_Init(SDL_INIT_VIDEO) == 0);
    SDL_Window* window = SDL_CreateWindow("Barony UI test", 0, 0, 64, 64,
        SDL_WINDOW_HIDDEN | SDL_WINDOW_OPENGL);
    CHECK(window);
    auto context = SDL_GL_CreateContext(window);
    CHECK(context);
    const auto& stats = barony::ui::images.stats();
    unsigned references = 0;
    std::unordered_map<std::string, Image*> unique;
    for (const auto& item : items["items"].GetObject()) {
        for (const auto& name : item.value["item_images"].GetArray()) {
            const std::string key = std::string("*#") + name.GetString();
            auto* icon = Image::get(key.c_str());
            CHECK(icon && icon->getSurf() && icon->getWidth() && icon->getHeight());
            CHECK(glIsTexture(icon->getTexID()));
            auto [it, inserted] = unique.emplace(key, icon);
            CHECK(inserted || it->second == icon);
            ++references;
        }
    }
    CHECK(stats.residents == unique.size() && !stats.denied && !stats.evictions);
    CHECK(references == 1988 && unique.size() == 562);
    CHECK(stats.cpu == 2909840 && stats.rsx == 3879040);
    std::printf("PASS item icons entries=%u unique=%u cpu=%u rsx_estimate=%u\n",
        references, unsigned(unique.size()), unsigned(stats.cpu), unsigned(stats.rsx));
    constexpr auto cursor = "images/system/selectedcursor.png";
    constexpr auto pressed = "images/ui/Glyphs/G_PS_X_Press00.png";
    constexpr auto released = "images/ui/Glyphs/G_PS_X00.png";
    const auto before = stats;
    barony::ui::warmInteractionPrompt("", "");
    CHECK(stats.residents == before.residents + 1);
    barony::ui::warmInteractionPrompt(pressed, released);
    CHECK(stats.residents == before.residents + 3 && stats.cpu == before.cpu + 8064 &&
        stats.rsx == before.rsx + 10752 && !stats.denied);
    for (int tick = 0; tick < 100; ++tick) {
        barony::ui::endFrame();
        for (const char* path : {cursor, tick % 50 < 25 ? pressed : released, released}) {
            auto* image = Image::get(path);
            CHECK(image && image->getSurf() && glIsTexture(image->getTexID()));
        }
    }
    CHECK(!stats.reloads && !stats.evictions && stats.residents == before.residents + 3);
    std::printf("PASS interaction cursor and both Use glyphs cpu=8064 rsx_estimate=10752\n");
    barony::ui::endFrame();
    const auto feedbackStart = stats;
    barony::ui::warmFeedback();
    for (const auto* path : barony::ui::commonFeedback) {
        auto* image = Image::get(path);
        CHECK(image && image->getSurf() && glIsTexture(image->getTexID()));
    }
    const auto extraCpu = stats.cpu - feedbackStart.cpu;
    const auto extraRsx = stats.rsx - feedbackStart.rsx;
    CHECK(stats.residents == feedbackStart.residents + 26);
    CHECK(extraCpu <= 512 * 1024 && extraRsx <= 512 * 1024 && !stats.denied);
    std::printf("PASS feedback images=26 cpu=%u rsx_estimate=%u\n", unsigned(extraCpu), unsigned(extraRsx));
    barony::ui::endFrame();
    // Keep one borrowed image pinned while clearing cold icons under pressure.
    const auto first = unique.begin();
    const auto* pinned = first->second->getSurf();
    const auto texture = first->second->getTexID();
    for (int n = 0; n < 5; ++n) {
        auto path = std::string(n + 1, '*') + "images/ui/LoadingScreen/backdrop2.png";
        auto* extra = Image::get(path.c_str());
        CHECK(extra && extra->getSurf() && extra->getWidth() == 1280);
    }
    CHECK(stats.evictions && !stats.denied);
    CHECK(pinned == first->second->getSurf() && texture == first->second->getTexID());
    barony::ui::endFrame();
    const auto cold = stats.reloads;
    barony::ui::warmInteractionPrompt(pressed, released);
    CHECK(stats.reloads == cold + 3 && !stats.denied);
    for (const auto& [name, icon] : unique) {
        CHECK(icon == Image::get(name.c_str()));
        CHECK(icon->getSurf() && glIsTexture(icon->getTexID()));
    }
    CHECK(stats.reloads && !stats.denied);
    std::printf("PASS stable image handles evictions=%u reloads=%u\n", stats.evictions, stats.reloads);
    Image::dumpCache();
    CHECK(!stats.residents && !stats.cpu && !stats.rsx && !stats.names);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    CHECK(PHYSFS_deinit());
    return 0;
}
