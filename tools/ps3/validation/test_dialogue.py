"""Exercise the game's dialogue timing and texture lifetime with counted stand-ins."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <cassert>
#include <memory>
#include <string>
using Uint32 = unsigned;
using real_t = double;
struct Field {};
struct SDL_Surface { std::string text; };
void SDL_FreeSurface(SDL_Surface* p) { delete p; }
unsigned ticks, blits, uploads, binds, live;
bool failUpload;
std::string displayed;
struct TempTexture {
    int w = 0, h = 0;
    std::string text;
    TempTexture() { ++live; }
    ~TempTexture() { --live; }
    void load(SDL_Surface* src, bool, bool) {
        ++uploads;
        if (!failUpload) { text = src->text; w = h = 1; }
    }
    void bind() { ++binds; displayed = text; }
};

@types@
@deactivate@
SDL_Surface* Dialogue_t::blitDialogueTooltip() {
    @invalidate@
    ++blits;
    SDL_FreeSurface(dialogueTooltipSurface);
    return dialogueTooltipSurface = new SDL_Surface{dialogueStrCurrent};
}
void Dialogue_t::update() {
    constexpr bool expired = false, singleDisplayDialogue = false;
    struct { int textDelay; } setting{1};
    @update@
void render(Dialogue_t* dialogue) {
    @upload@
    @cleanup@
}

int main() {
    {
        Dialogue_t attack(0);
        attack.active = true;
        attack.dialogueType = DIALOGUE_ATTACK;
        attack.dialogueStrFull = "En garde!";
        for (ticks = 1; ticks <= 150; ++ticks) {
            attack.update();
            render(&attack);
            render(&attack);
#ifdef BARONY_PS3
            assert(displayed == attack.dialogueStrFull);
#else
            assert(displayed == attack.dialogueStrFull.substr(0, ticks));
#endif
        }
        assert(binds == 300);
#ifdef BARONY_PS3
        assert(blits == 1 && uploads == 1 && live == 1);
#else
        assert(blits == 150 && uploads == 300 && live == 0);
#endif
        Dialogue_t npc(1);
        npc.active = true;
        npc.dialogueType = DIALOGUE_NPC;
        npc.dialogueStrFull = "abcd";
        for (unsigned i = 1; i <= 8; ++i, ++ticks) {
            npc.update();
            npc.update();
            render(&npc);
            assert(displayed == npc.dialogueStrFull.substr(0, i));
            render(&attack);
            assert(displayed == attack.dialogueStrFull);
        }
#ifdef BARONY_PS3
        assert(blits == 5 && uploads == 5 && live == 2);
        npc.deactivate();
        assert(live == 1 && !npc.dialogueTooltipSurface);
        npc.active = true;
        npc.dialogueType = DIALOGUE_ATTACK;
        npc.dialogueStrFull = "wxyz";
        npc.update();
        failUpload = true;
        render(&npc);
        assert(!npc.dialogueTexture);
        failUpload = false;
        render(&npc);
        assert(displayed == "wxyz" && live == 2);
        npc.active = false;
        for (int i = 0; i < 10; ++i) { ++ticks; npc.update(); }
        assert(!npc.dialogueTexture && live == 1);
#endif
    }
    assert(live == 0);
}
"""


def section(source, start, end):
    first = source.index(start)
    return source[first:source.index(end, first)]


if __name__ == "__main__":
    src = Path(__file__).resolve().parents[3] / "src"
    header = (src / "player.hpp").read_text(encoding="utf-8")
    ui = (src / "ui/GameUI.cpp").read_text(encoding="utf-8")
    gl = (src / "opengl.cpp").read_text(encoding="utf-8")
    prefix = "Player::WorldUI_t::WorldTooltipDialogue_t::"
    update = section(ui, prefix + "Dialogue_t::update()", "void " + prefix + "createDialogueTooltip")
    blit = section(ui, prefix + "Dialogue_t::blitDialogueTooltip()", "auto& setting")
    draw = section(gl, "void glDrawWorldDialogueSprite(", "void glDrawWorldUISprite(")
    blocks = {
        "types": section(header, "enum DialogueType_t", "Dialogue_t playerDialogue;"),
        "deactivate": section(ui, "void " + prefix + "Dialogue_t::deactivate()",
                              "void " + prefix + "update()").replace(prefix, ""),
        "invalidate": blit[blit.index("{") + 1:],
        "update": update[update.index("if ( ticks != updatedThisTick )"):],
        "upload": section(draw, "if (dialogue->alpha", "// depth range"),
        "cleanup": section(draw, "// cleanup", "// reset GL state"),
    }
    code = FIXTURE
    for name, block in blocks.items():
        code = code.replace(f"@{name}@", block)
    with tempfile.TemporaryDirectory() as tmp:
        for flags in ([], ["-DBARONY_PS3"]):
            subprocess.run(["g++", "-std=c++17", "-O1", "-fsanitize=address,undefined",
                            "-no-pie", *flags, "-x", "c++", "-", "-o", "test"],
                           input=code, text=True, cwd=tmp, check=True)
            subprocess.run(["./test"], cwd=tmp, check=True, timeout=10)
    print("PASS instant PS3 taunts, progressive NPC and desktop text, texture reuse, retry and release")
