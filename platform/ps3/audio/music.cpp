#include "music.hpp"

#include "src/main.hpp"
#include "src/game.hpp"
#include "src/files.hpp"
#include "src/entity.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include "src/ui/MainMenu.hpp"
#include <cstring>

namespace barony::audio {
namespace {
bool named(const char* name) {
    return !std::strcmp(map.name, name);
}

template<size_t N>
bool region(const char (&name)[N]) {
    return !std::strncmp(map.name, name, N - 1);
}

bool shopping() {
    if (!shoparea || named("Mages Guild") || clientnum < 0 || clientnum >= MAXPLAYERS)
        return false;
    const auto* player = players[clientnum];
    if (!player || !player->entity || player->entity->x < 0 || player->entity->y < 0)
        return false;
    const auto x = unsigned(player->entity->x / 16);
    const auto y = unsigned(player->entity->y / 16);
    return x < map.width && y < map.height && shoparea[y + x * map.height];
}

bool gameOver() {
    if (clientnum < 0 || clientnum >= MAXPLAYERS || !stats[clientnum] || stats[clientnum]->HP > 0)
        return false;
    if (splitscreen) {
        for (int i = 0; i < MAXPLAYERS; ++i) {
            if (!client_disconnected[i] && stats[i] && stats[i]->HP > 0) return false;
        }
    }
    return true;
}

// Keep one ambient theme for this map, including after combat. Avoid
// advancing any gameplay random stream on a wall-clock-dependent poll.
template<size_t N>
const char* theme(const char* const (&tracks)[N], bool fighting) {
    return tracks[fighting ? 0 : 1 + mapseed % (N - 1)];
}

const char* levelMusic() {
    if (gameOver()) return "sound/Death.ogg";
    // Match handleLevelMusic's boss sprites, including remote entities.
    for (auto* n = map.creatures ? map.creatures->first : nullptr; n; n = n->next) {
        const auto* entity = static_cast<Entity*>(n->element);
        if (!entity) continue;
        switch (entity->sprite) {
            case 274: return "music/herxboss.ogg";
            case 304: return "music/devil.ogg";
            case 239: if (!named("Hell Boss")) return "music/minotaur00.ogg"; break;
            case 646: case 650: return "music/sanctum.ogg";
        }
    }
    if (named("Hell Boss")) return "music/escape.ogg";
    const bool fighting = combat && !named("Sanctum");
    if (!fighting && shopping()) return "music/shop.ogg";

    static const char* const mines[] = {"music/mines00.ogg", "music/mines01.ogg",
        "music/mines02.ogg", "music/mines03.ogg", "music/mines04.ogg"};
    static const char* const swamp[] = {"music/swamp00.ogg", "music/swamp01.ogg",
        "music/swamp02.ogg", "music/swamp03.ogg"};
    static const char* const labyrinth[] = {"music/labyrinth00.ogg", "music/labyrinth01.ogg", "music/labyrinth02.ogg"};
    static const char* const ruins[] = {"music/ruins00.ogg", "music/ruins01.ogg", "music/ruins02.ogg"};
    static const char* const underworld[] = {"music/underworld00.ogg", "music/underworld01.ogg", "music/underworld02.ogg"};
    static const char* const hell[] = {"music/hell00.ogg", "music/hell01.ogg", "music/hell02.ogg"};
    static const char* const caves[] = {"music/caves00.ogg", "music/caves01.ogg", "music/caves02.ogg"};
    static const char* const citadel[] = {"music/citadel00.ogg", "music/citadel01.ogg", "music/citadel02.ogg"};
    static const char* const fortress[] = {"music/fortress00.ogg", "music/fortress01.ogg", "music/fortress02.ogg"};

    if (region("The Mines")) return theme(mines, fighting);
    if (region("The Swamp") || (fighting && region("The Temple"))) return theme(swamp, fighting);
    if (region("The Labyrinth") || (fighting && std::strstr(map.name, "Minotaur"))) return theme(labyrinth, fighting);
    if (region("The Ruins")) return theme(ruins, fighting);
    if (region("Underworld")) return theme(underworld, fighting);
    if (region("Hell")) return theme(hell, fighting);
    if (region("Caves")) return theme(caves, fighting);
    if (region("Citadel") || region("Sanctum")) return theme(citadel, fighting);
    if (!std::strncmp(map.filename, "fortress", 8)) return theme(fortress, fighting);

    // Use the same fallback tracks as the PC game for optional music
    // absent from the supplied data (Gnomish Mines, Hamlet, lairs).
    if (named("Cockatrice Lair")) return caves[fighting ? 0 : 2];
    if (named("Bram's Castle")) return citadel[fighting ? 0 : 2];
    if (fighting) return mines[0];
    if (named("Minetown") || named("The Gnomish Mines")) return "music/minetown.ogg";
    if (named("The Mystic Library")) return "music/library.ogg";
    if (named("The Minotaur Maze")) return "music/minotaur01.ogg";
    if (named("The Temple")) return "music/temple.ogg";
    if (named("Mages Guild")) return mines[4];
    if (region("Tutorial ")) return "music/tutorial.ogg";
    return "music/intermission.ogg";
}
} // namespace

const char* currentAudioTheme() {
    return holidayThemeDirs[getCurrentHoliday()];
}

const char* chooseMusic() {
    static const char* current = "music/intro.ogg";
    // The loader can replace the entity lists and shop mask asynchronously.
    if (loading) return current;
    if (MainMenu::isCutsceneActive())
        current = intro ? "sound/ui/StoryMusicV3.ogg" : "music/endgame.ogg";
    else if (intro)
        current = introstage == -1 ? "music/splash.ogg" : "music/intro.ogg";
    else
        current = levelMusic();
    return current;
}
}
