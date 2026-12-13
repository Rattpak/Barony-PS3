"""Compile the actual skill panel choices and field layout with counted mock resources."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <cassert>
#include <cstring>
#include <string>
template<class T> struct ConsoleVariable {
    T value;
    ConsoleVariable(const char*, T v): value(v) {}
    T& operator*() { return value; }
};
int probes = 0, images = 0, texts = 0;
const char* PHYSFS_getRealDir(const char* key) {
    ++probes;
    assert(!std::strncmp(key, "images/ui/SkillSheet/", 21));
    return std::strstr(key, "missing") ? nullptr : "data";
}
struct Image {
    static Image* get(const char* key) {
        ++images;
        static Image ready;
        return std::strstr(key, "missing") ? nullptr : &ready;
    }
    int getWidth() { return 448; }
};
struct Frame {
    bool blit = false;
    void setBlitChildren(bool enabled) { blit = enabled; }
};
#include "skills.inc"

struct Font {
    static Font* get(const char*) { static Font face; return &face; }
    int sizeText(const char* value, int* width, int*) {
        *width = 4 + 8 * int(std::strlen(value));
        return 0;
    }
};
struct Text {
    static constexpr char fontBreak = '\b';
    std::string name;
    int countNumTextLines() const;
    static Text* get(const char* value, const char*, int, int) {
        ++texts;
        static Text cached;
        cached.name = value;
        return &cached;
    }
    int getNumTextLines() const { return countNumTextLines(); }
    int getWidth() const { return 4 + 8 * int(name.size()); }
};
struct Field {
    const char* text = "";
    int textlen = 256, textColor = 0, outlineColor = 0;
    int w = 0;
    std::string font = "test";
    bool needsWrap = false;
    const Field& getSize() const { return *this; }
    int getNumTextLines() const;
    void reflowTextToFit(int, bool);
};
#include "layout.inc"

int main() {
    Frame panel;
    create(&panel);
#ifdef BARONY_PS3
    constexpr bool composite = false;
#else
    constexpr bool composite = true;
#endif
    assert(panel.blit == composite);
    for (int i = 0; i < 5; ++i) {
        open(&panel);
        assert(panel.blit == composite);
    }
    *cvar_skillsheet_blit = !composite;
    open(&panel);
    assert(panel.blit != composite);
    assert(hasSkillPanel("*#images/ui/SkillSheet/UI_Skills_Desc_Full_448x88.png"));
    assert(!hasSkillPanel("*#images/ui/SkillSheet/missing.png"));
    *cvar_skillsheet_optimise = false;
    assert(!hasSkillPanel("*#images/ui/SkillSheet/UI_Skills_Desc_Full_448x88.png"));
    Field field;
    for (const char* value : {"", "Skill", "Title\nValue", "\n\n", "a\nb\n", "a\nb\bfont\nsuffix"}) {
        field.text = value;
        assert(field.getNumTextLines() == Text{value}.countNumTextLines());
    }
    field.text = "Spellcasting";
    field.w = 100;
    field.reflowTextToFit(0, true);
    assert(!field.needsWrap);
    field.w--;
    field.reflowTextToFit(0, true);
    assert(field.needsWrap);
#ifdef BARONY_PS3
    assert(probes == 2 && !images && !texts);
#else
    assert(!probes && images == 3 && texts == 8);
#endif
}
"""


if __name__ == "__main__":
    ui = Path(__file__).resolve().parents[3] / "src/ui"
    game = (ui / "GameUI.cpp").read_text(encoding="utf-8")
    field = (ui / "Field.cpp").read_text(encoding="utf-8")
    text = (ui / "Text.cpp").read_text(encoding="utf-8")
    create = game.index("skillBackground->setBlitChildren(")
    begin = game.rindex("#ifdef BARONY_PS3", 0, game.index("cvar_skillsheet_blit("))
    skills = game[begin:game.index("void Player::SkillSheet_t::openSkillSheet()", begin)]
    skills += "void create([[maybe_unused]] Frame* skillBackground) {\n"
    skills += game[game.rindex("#ifndef BARONY_PS3", 0, create):game.index("#endif", create)+6]
    skills += "\n}\nvoid open(Frame* innerFrame) {\n"
    change = game.index("innerFrame->setBlitChildren(", begin)
    skills += game[change:game.index(";", change)+1] + "\n}\n"
    begin = game.index("static ConsoleVariable<bool> cvar_skillsheet_optimise(")
    skills += game[begin:game.index("void Player::SkillSheet_t::processSkillSheet()", begin)]
    begin = text.index("int Text::countNumTextLines()")
    layout = text[begin:text.index("\n}", begin)+2]
    layout += "\n" + field[field.index("int Field::getNumTextLines()"):field.index("SDL_Rect Field::getAbsoluteSize()")]
    layout += field[field.index("void Field::reflowTextToFit("):field.index('std::string reflowText = "";')]
    layout += "(void)characterOffset;\nneedsWrap = true;\n}\n"
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        (out / "skills.inc").write_text(skills)
        (out / "layout.inc").write_text(layout)
        (out / "test.cpp").write_text(FIXTURE)
        for flags in ([], ["-DBARONY_PS3", "-DBARONY_PS3_CONTENT_INDEX"]):
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-no-pie", *flags,
                            "test.cpp", "-o", "test"], cwd=out, check=True)
            subprocess.run(["./test"], cwd=out, check=True, timeout=10)
    print("PASS PS3 direct skill sheet, indexed panel fallback, line count and width without uploads, desktop defaults")
