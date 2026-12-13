"""Exercise real enemy bar keys, upload ownership and floor teardown under ASan."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <cassert>
#include <string>
#include <unordered_map>
#include <vector>
#include "platform/ps3/ui/enemy_bar_state.hpp"

unsigned ticks, uploads, textures, peak, surfaces;
int fail;
constexpr int MAXPLAYERS = 2;
struct Frame { struct image_t { Uint32 color; }; };
void getColor(Uint32 c, Uint8*, Uint8*, Uint8*, Uint8* a) { *a = c & 255; }
void actPlayer() {}
void actMonster() {}
struct Entity { void (*behavior)() = actMonster; int effectShapeshift = 0; };
struct TempTexture {
    int texid = fail != 3, w = 0, h = 0;
    TempTexture() { ++textures; }
    ~TempTexture() { --textures; }
    void load(SDL_Surface* source, bool clamp, bool point) {
        assert(!clamp && point);
        if (fail == 4) return;
        w = source->w;
        h = source->h;
        ++uploads;
    }
};
SDL_Surface* surface(int width, int height) {
    ++surfaces;
    if (surfaces > peak) peak = surfaces;
    return new SDL_Surface{width, height};
}
void SDL_FreeSurface(SDL_Surface* s) { assert(surfaces); --surfaces; delete s; }
struct EnemyHPDamageBarHandler {
    static inline bool bEnemyBarSimpleBlit = true;
    static void dumpCache();
    struct EnemyHPDetails {
        @masks@
        ~EnemyHPDetails();
        @fields@
    };
    std::unordered_map<Uint32, EnemyHPDetails> HPBars;
} enemyHPDamageBarHandler[MAXPLAYERS];

SDL_Surface* EnemyHPDamageBarHandler::EnemyHPDetails::blitEnemyBarStatusEffects(int, bool* failed) {
    if (fail == 1) { *failed = true; return nullptr; }
    return enemy_statusEffects1 ? surface(34, 34) : nullptr;
}
SDL_Surface* EnemyHPDamageBarHandler::EnemyHPDetails::blitEnemyBar(int, SDL_Surface* status) {
    return fail == 2 ? nullptr : surface(562, 44 + (status ? status->h : 0));
}
@phase@
@refresh@
@clear@

int main() {
    using Handler = EnemyHPDamageBarHandler;
    Entity entity;
    Frame::image_t image{255};
    auto& bars = enemyHPDamageBarHandler[0].HPBars;
    auto& first = bars[1];
    auto update = [&](auto& bar, int damage, const char* label="Rat") {
        refreshEnemyBarTexture(bar, 0, &entity, 548, 44, 64, damage, label, {{&image, 0}});
        assert(!surfaces);
    };
    for (int i = 0; i < 300; ++i) { ++ticks; update(first, 100); }
    assert(uploads == 1 && textures == 1 && first.barState.statusHeight == 0);
    first.enemy_statusEffects1 = 1;
    for (fail = 1; fail <= 4; ++fail) {
        update(first, 100);
        assert(uploads == 1 && textures == 1 && first.barState.statusHeight == 0);
    }
    fail = 0;
    update(first, 100);
    assert(uploads == 2 && first.worldTexture->h == 78 && first.barState.statusHeight == 34);
    first.enemy_statusEffectsLowDuration1 = 1;
    ticks = 0; update(first, 100);
    ticks = 11; update(first, 100);
    ticks = 12; update(first, 100);
    assert(uploads == 4);
    image.color = 100; update(first, 100);
    image.color = 50; update(first, 100);
    assert(uploads == 5);
    entity.behavior = actPlayer;
    update(first, 100);
    entity.effectShapeshift = 3;
    update(first, 100);
    update(first, 100, "Giant rat");
    assert(uploads == 8);
    Handler::bEnemyBarSimpleBlit = false;
    update(first, 100); update(first, 100);
    Handler::bEnemyBarSimpleBlit = true;
    update(first, 100); update(first, 100);
    assert(uploads == 11);
    for (unsigned i = 0; i < 100000; ++i) {
        auto& bar = bars[i % 20];
        bar.enemy_statusEffects1 = i;
        bar.enemy_statusEffects5 = i * 17;
        update(bar, i % 548);
        assert(textures <= 20);
    }
    assert(textures == 20 && peak == 2);
    Handler::dumpCache();
    assert(!textures && !surfaces && bars.empty());
    auto before = uploads;
    update(bars[1], 100);
    assert(uploads == before + 1 && textures == 1);
    bars.erase(1);
    assert(!textures);
}
"""


def extract(source, start, end):
    begin = source.index(start)
    return source[begin:source.index(end, begin)]


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    ui = (root / "src/ui/GameUI.cpp").read_text(encoding="utf-8")
    header = (root / "src/interface/interface.hpp").read_text(encoding="utf-8")
    details = header[header.index("struct EnemyHPDetails"):]
    blocks = {
        "masks": extract(details, "Uint32 enemy_statusEffects1", "bool lowPriorityTick"),
        "fields": extract(details, "TempTexture* worldTexture", "void updateWorldCoordinates"),
        "phase": extract(ui, "static bool enemyBarBlinkPhase", "#ifndef BARONY_PS3"),
        "refresh": extract(ui, "EnemyHPDamageBarHandler::EnemyHPDetails::~EnemyHPDetails()",
                           "void Player::HUD_t::updateEnemyBar2("),
        "clear": extract(ui, "void EnemyHPDamageBarHandler::dumpCache()", "void Player::HUD_t::updateEnemyBar("),
    }
    code = FIXTURE
    for name, block in blocks.items():
        code = code.replace(f"@{name}@", block)
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "SDL.h").write_text(
            "using Uint32 = unsigned; using Uint8 = unsigned char;\n"
            "struct SDL_Surface { int w, h; }; void SDL_FreeSurface(SDL_Surface*);\n")
        subprocess.run(["g++", "-std=c++17", "-DBARONY_PS3", "-Wall", "-Wextra", "-Werror",
                        "-O1", "-fsanitize=address,undefined", "-no-pie", "-I.", "-I", str(root),
                        "-x", "c++", "-", "-o", "test"], input=code, text=True, cwd=tmp, check=True)
        subprocess.run(["./test"], cwd=tmp, timeout=15, check=True)
    print("PASS 100000 enemy bar changes, 20 enemies, peak 2 scratch surfaces, zero retained, retry and reload")
