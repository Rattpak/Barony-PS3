#include "src/ui/Image.hpp"
#include "platform/ps3/ui/menu_warmup.hpp"
#include "platform/ps3/ui/prompt.hpp"
#include <rapidjson/document.h>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <vector>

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
    auto warmed = stats;
    constexpr auto feedbackCount = std::size(barony::ui::commonFeedback);
    CHECK(warmed.residents == feedbackStart.residents + feedbackCount);
    for (const auto* path : barony::ui::commonFeedback) {
        auto* image = Image::get(path);
        CHECK(image && image->getSurf() && glIsTexture(image->getTexID()));
    }
    const auto extraCpu = warmed.cpu - feedbackStart.cpu;
    const auto extraRsx = warmed.rsx - feedbackStart.rsx;
    const auto readData = [root](const char* name, rapidjson::Document& doc) {
        std::ifstream file(std::string(root) + "/data/" + name);
        std::string data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        return !doc.Parse(data.c_str()).HasParseError() && doc.IsObject();
    };
    rapidjson::Document hud, skills, effects;
    CHECK(readData("HUD_settings.json", hud) && hud.HasMember("damage_indicators"));
    CHECK(readData("skillsheet_entries.json", skills) && skills.HasMember("skill_background_icons"));
    CHECK(readData("status_effects.json", effects) && effects.HasMember("effects"));
    struct Footprint { std::size_t cpu = 0, rsx = 0; };
    Footprint indicators, notices, grave;
    // Recreate keys from runtime consumers, independently of the warmup list.
    // A sampler mismatch allocates a second texture, even for the same file.
    const auto cached = [&](const std::string& key, Footprint& group) {
        auto* image = Image::get(key.c_str());
        const auto* surf = image ? image->getSurf() : nullptr;
        if (!surf || !glIsTexture(image->getTexID()) || stats.residents != warmed.residents ||
                stats.reloads != warmed.reloads || stats.evictions != warmed.evictions ||
                stats.cpu != warmed.cpu || stats.rsx != warmed.rsx || stats.denied) {
            std::printf("FAIL feedback cache hit %s\n", key.c_str());
            return false;
        }
        group.cpu += surf->pitch * surf->h;
        group.rsx += barony::gpu::detail::storage(surf->w, surf->h, false).bytes;
        return true;
    };
    Footprint header;
    for (const char* part : {"TL", "T", "TR"})
        CHECK(cached(std::string("*#images/ui/Inventory/tooltips/Hover_") + part + "00_2x.png", header));
    std::printf("PASS two-line tooltip cpu=%u rsx_estimate=%u\n", unsigned(header.cpu), unsigned(header.rsx));
    for (const char* group : {"animation_on_damage", "animation_on_blocking"}) {
        for (const auto& frame : hud["damage_indicators"][group].GetArray()) {
            CHECK(cached(std::string(frame.GetString()) + "_3x.png", indicators));
        }
    }
    for (const auto* corner : {"TL", "TR", "BL", "BR"}) {
        CHECK(cached(std::string("*images/ui/Main Menus/Selector_") + corner + ".png", notices));
    }
    for (const auto* glyph : {pressed, released}) {
        CHECK(cached(std::string("*") + glyph, notices));
    }
    const std::string hp = "*#images/ui/HUD/hpmpbars/HUD_Bars_HP";
    for (const auto* part : {"Mid_0", "Bot_0", "End_F0"}) {
        for (int frame = 1; frame <= 3; ++frame) {
            CHECK(cached(hp + part + std::to_string(frame) + ".png", notices));
        }
    }
    CHECK(cached(hp + "End_F04.png", notices));
    CHECK(cached(effects["effects"]["EFF_BLEEDING"]["img_path"].GetString(), notices));
    for (const auto* tier : {"default", "novice"}) {
        CHECK(cached(skills["skill_background_icons"][tier].GetString(), notices));
    }
    CHECK(cached("*images/ui/HUD/HUD_SkillUp_BG_00.png", notices));
    CHECK(cached("*images/ui/HUD/HUD_SkillUp_BG20_00.png", notices));
    CHECK(notices.cpu == 110880 && notices.rsx == 125696);
    std::printf("PASS selectors, Cross glyphs, damage flashes, bleed and skill backgrounds cpu=%u rsx_estimate=%u\n",
        unsigned(notices.cpu), unsigned(notices.rsx));
    for (const auto* path : {"*images/ui/GameOver/UI_GameOver_BG_02E.png",
            "images/ui/GameOver/UI_GameOver_Button_Quit_02.png",
            "images/ui/GameOver/UI_GameOver_Button_Lobby_02.png",
            "images/ui/GameOver/UI_GameOver_Button_Restart_02.png"}) {
        CHECK(cached(path, grave));
    }
    CHECK(grave.cpu == 718784 && grave.rsx == 736000);
    CHECK(extraCpu - grave.cpu <= 512 * 1024 && extraRsx - grave.rsx <= 512 * 1024);
    std::printf("PASS feedback images=%u cpu=%u rsx_estimate=%u, four gameover cache hits\n",
        unsigned(feedbackCount), unsigned(extraCpu), unsigned(extraRsx));
    barony::ui::endFrame();
    struct Skill { std::string skillIconPath; };
    std::vector<Skill> entries;
    for (const auto& skill : skills["skills"].GetArray())
        entries.push_back({skill["icon_base_path"].GetString()});
    struct Bindings {
        std::string getGlyphPathForBinding(const std::string& name, bool pressed) const {
            if (name == "Interact Tooltip Next")
                return pressed ? "images/ui/Glyphs/G_Direct_00.png" : "images/ui/Glyphs/G_Direct_Down_Press00.png";
            if (name == "Hotbar Up / Select" && pressed) return "images/ui/Glyphs/G_PS_Tri_Press00.png";
            return {};
        }
    };
    const auto combatStart = stats;
    barony::ui::warmCombatFeedback(entries, Bindings{});
    warmed = stats;
    CHECK(warmed.residents == combatStart.residents + std::size(barony::ui::spellFeedback) + entries.size() + 3);
    barony::ui::endFrame();
    Footprint combat;
    for (const auto& entry : entries) CHECK(cached(entry.skillIconPath, combat));
    for (const auto* glyph : {"G_Direct_Down_Press00", "G_Direct_00", "G_PS_Tri_Press00"})
        CHECK(cached(std::string("images/ui/Glyphs/") + glyph + ".png", combat));
    const std::string mp = "*#images/ui/HUD/hpmpbars/HUD_Bars_MP";
    for (const auto* part : {"Mid_0", "Bot_0", "End_F0"})
        for (int frame = 1; frame <= 3; ++frame)
            CHECK(cached(mp + part + std::to_string(frame) + ".png", combat));
    for (const auto* end : {"00", "00b", "00c", "00d", "04"})
        CHECK(cached(mp + "End_F" + end + ".png", combat));
    for (char c = 'a'; c <= 'd'; ++c)
        CHECK(cached(std::string("*#images/ui/HUD/xpbar/HUD_Exp_SandCap_00") + c + ".png", combat));
    for (const auto* path : {"#*images/ui/HUD/HUD_NewSpell_Border_00.png",
            "*images/ui/HUD/HUD_NewSpell_BG_00.png", "#*images/ui/HUD/HUD_NewSpell_BG_Cap_00.png",
            "*#images/ui/Shop/Button_X_00.png"}) CHECK(cached(path, combat));
    for (int frame = 0; frame < 5; ++frame)
        CHECK(cached("*#images/ui/HUD/HUD_NewSpell_Gleam_0" + std::to_string(frame) + ".png", combat));
    for (const auto* corner : {"TL", "TR", "BL", "BR"})
        CHECK(cached(std::string("*#images/ui/Inventory/Selector_") + corner + ".png", combat));
    for (const auto* corner : {"TL", "T", "TR"})
        CHECK(cached(std::string("*#images/ui/Inventory/tooltips/Hover_") + corner + "00_TitleOnly.png", combat));
    for (int frame = 0; frame < 3; ++frame)
        CHECK(cached("images/ui/Inventory/tooltips/ExclamationAnim0" + std::to_string(frame) + ".png", combat));
    CHECK(cached(items["items"]["spell_item"]["icon_label_path"].GetString(), combat));
    CHECK(combat.cpu == warmed.cpu - combatStart.cpu && combat.rsx == warmed.rsx - combatStart.rsx);
    CHECK(combat.cpu <= 256 * 1024 && combat.rsx <= 256 * 1024);
    std::printf("PASS combat images=%u skills=%u cpu=%u rsx_estimate=%u, no reloads during first use\n",
        warmed.residents - combatStart.residents, unsigned(entries.size()), unsigned(combat.cpu), unsigned(combat.rsx));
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
    for (const auto* banner : {static_cast<const char*>(nullptr),
            "*#images/ui/Main Menus/Banners/banner_holidays.png",
            "*#images/ui/Main Menus/Banners/banner_halloween.png"}) {
        barony::ui::MenuWarmup menu(banner);
        CHECK(menu.count() == (banner ? 32 : 31));
        for (unsigned i = 0; !menu.done(); ++i) {
            menu.step();
            CHECK(menu.ready() == i + 1 && stats.residents == i + 1);
            barony::ui::endFrame();
        }
        CHECK(stats.cpu == (banner ? 1613836 : 1470348) && stats.rsx == (banner ? 1680192 : 1534272));
        // The loading animation eventually exceeds the image pool. All menu
        // keys must still hit the same uploaded textures after handoff.
        const auto evictions = stats.evictions;
        for (int i = 0; i < 36; ++i) {
            menu.step();
            const auto path = "images/ui/LoadingScreen/boulder" + std::to_string(i % 30) + ".png";
            CHECK(Image::get(path.c_str())->getTexID());
            barony::ui::endFrame();
        }
        CHECK(stats.evictions > evictions && !stats.denied);
        const auto reloads = stats.reloads;
        barony::ui::MenuWarmup again(banner);
        while (!again.done()) again.step();
        CHECK(again.ready() == menu.count() && stats.reloads == reloads);
        std::printf("PASS menu textures=%u after 36 loading frames, no reloads\n", menu.count());
        Image::dumpCache();
        CHECK(!stats.residents && !stats.cpu && !stats.rsx && !stats.names);
    }
    // Reuse the same caller address for different assets and sampler flags.
    // Compare against the explicit hash path, which bypasses the shortcut.
    CHECK(!Image::get(nullptr) && !Image::get(""));
    char key[96];
    for (const char* prefix : {"", "*", "#", "*#", "#*", ""}) {
        for (const char* path : {pressed, released}) {
            snprintf(key, sizeof key, "%s%s", prefix, path);
            auto* expected = Image::get(Image::hash(key), key);
            CHECK(expected && Image::get(key) == expected && Image::get(key) == expected);
            CHECK(std::strcmp(expected->getName(), key) == 0 && glIsTexture(expected->getTexID()));
        }
    }
    CHECK(stats.residents == 10);
    Image::dumpCache();
    CHECK(!stats.names && !stats.residents);
    CHECK(Image::get(key) && stats.residents == 1);
    Image::dumpCache();

    // Touch a hot wrapper by name only. The untouched one should lose
    // its pixels under pressure but remain usable through the same hint.
    char names[2][96];
    snprintf(names[0], sizeof names[0], "*%s", pressed);
    snprintf(names[1], sizeof names[1], "#%s", released);
    auto* hotIcon = Image::get(names[0]);
    auto* coldIcon = Image::get(names[1]);
    CHECK(hotIcon && coldIcon && hotIcon != coldIcon);
    const auto hotTexture = hotIcon->getTexID();
    barony::ui::endFrame();
    CHECK(Image::get(names[0]) == hotIcon);
    const auto prePressure = stats;
    for (int i = 1; i <= 5; ++i) {
        const auto path = std::string(i, '*') + "images/ui/LoadingScreen/backdrop2.png";
        auto* image = Image::get(Image::hash(path.c_str()), path.c_str());
        CHECK(image && image->getSurf());
    }
    barony::ui::endFrame();
    CHECK(stats.evictions == prePressure.evictions + 1);
    CHECK(hotIcon->getTexID() == hotTexture && stats.reloads == prePressure.reloads);
    CHECK(Image::get(names[1]) == coldIcon && coldIcon->getSurf());
    CHECK(stats.reloads == prePressure.reloads + 1 && !stats.denied);
    Image::dumpCache();
    CHECK(!stats.names && !stats.residents && !stats.cpu && !stats.rsx);
    std::puts("PASS image hints, mutable paths, sampler flags, pinning, eviction and cache clear");
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    CHECK(PHYSFS_deinit());
    return 0;
}
