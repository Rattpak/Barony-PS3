#pragma once

#include <SDL.h>
#include <array>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>

namespace barony::ui {
// The desktop cache owns an SDL surface for every intermediate damage
// width until the floor ends. On PS3 the RSX already holds a copy. Keep
// only the identity of that copy, scoped to the active HP bar.
struct EnemyBarPixels {
    int width, height, hp, damage, form;
    unsigned skulls;
    bool blink;
    std::array<Uint32, 10> effects;
    bool operator==(const EnemyBarPixels& rhs) const {
        return width == rhs.width && height == rhs.height && hp == rhs.hp &&
            damage == rhs.damage && form == rhs.form && skulls == rhs.skulls &&
            blink == rhs.blink && effects == rhs.effects;
    }
};

struct EnemyBarState {
    EnemyBarPixels pixels{};
    char name[129]{}; // createEnemyBar uses a 128-byte name field.
    int statusHeight = 0;
    bool valid = false;

    template<class Details>
    void refresh(Details& bar, int player, const EnemyBarPixels& next,
                 const char* label, bool simple) {
        if (simple && valid && bar.worldTexture && pixels == next &&
            !std::strcmp(name, label)) return;

        using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;
        bool failed = false;
        Surface status(bar.blitEnemyBarStatusEffects(player, &failed), SDL_FreeSurface);
        if (failed) return;
        Surface sprite(bar.blitEnemyBar(player, status.get()), SDL_FreeSurface);
        if (!sprite) return;

        // TempTexture::load sets its dimensions only after copying to RSX.
        // Commit the new key and offsets only on success. Retry on failure.
        using Texture = typename std::remove_pointer<decltype(bar.worldTexture)>::type;
        std::unique_ptr<Texture> fresh(new (std::nothrow) Texture);
        if (!fresh || !fresh->texid) return;
        fresh->load(sprite.get(), false, true);
        if (fresh->w != sprite->w || fresh->h != sprite->h) return;
        delete bar.worldTexture;
        bar.worldTexture = fresh.release();
        statusHeight = status ? status->h : 0;
        pixels = next;
        const auto length = std::strlen(label);
        valid = simple && length < sizeof name;
        if (valid) std::memcpy(name, label, length + 1);
    }
};
} // namespace barony::ui
