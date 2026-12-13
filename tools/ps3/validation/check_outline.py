"""Run with x64 MSVC and the host build's SDL libraries. Pass a HUD TTF path."""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
DEPS = ROOT / "out/ps3/host/deps/x64-windows"
UI = ROOT / "src/ui"

HEADER = r"""
#pragma once
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_ttf.h>
#include <string>
inline const char* PHYSFS_getRealDir(const char*) { return nullptr; }
inline const char* PHYSFS_getDirSeparator() { return "/"; }
inline void printlog(const char*, ...) { std::abort(); }
"""

TEST = r"""
#include "ui/Font.cpp"
#include <cassert>
#include <chrono>
static void dropPixels() { std::abort(); }
static SDL_Surface* draw(Font* font, const std::string& strToRender, bool original) {
    TTF_Font* ttf = font->getTTF();
    SDL_Color colorText{210,230,160,255}, colorOutline{18,12,40,255};
    SDL_Surface* surf = nullptr;
    if (original) {
        int outline = font->getOutline();
        TTF_SetFontOutline(ttf, outline);
        if (!outline) return TTF_RenderUTF8_Blended(ttf, strToRender.c_str(), colorText);
        surf = TTF_RenderUTF8_Blended(ttf, strToRender.c_str(), colorOutline);
        TTF_SetFontOutline(ttf, 0);
        auto* text = TTF_RenderUTF8_Blended(ttf, strToRender.c_str(), colorText);
        SDL_Rect rect{outline,outline};
        SDL_BlitSurface(text, nullptr, surf, &rect);
        SDL_FreeSurface(text);
    } else {
        // TEXT_DRAW
    }
    return surf;
}
int main() {
    assert(TTF_Init() == 0);
    auto& cache = barony::platform::fonts();
    auto* hud = Font::get("hud.ttf#16#2");
    assert(hud->getOutlineTTF() && cache.faces.size() == 2);
    assert(cache.faces.at(hud->getTTF()) == cache.faces.at(hud->getOutlineTTF()));
    auto* plain = Font::get("hud.ttf#16");
    assert(!plain->getOutlineTTF());
    for (int i=17; i<28; ++i)
        assert(Font::get(("hud.ttf#"+std::to_string(i)+"#2").c_str())->getOutlineTTF());
    auto* fallback = Font::get("hud.ttf#28#2");
    assert(!fallback->getOutlineTTF() && cache.faces.size()==26);
    const char* lines[]={"Slow", "Iron Gate", "Excellent (+2)", "5 MP", "Cast", "Potion", "12345"};
    for (auto* font : {hud, plain, fallback}) for (const char* line : lines) {
        auto* a=draw(font,line,true);
        auto* b=draw(font,line,false);
        assert(a && b && a->w==b->w && a->h==b->h && a->pitch==b->pitch);
        assert(!std::memcmp(a->pixels,b->pixels,a->h*a->pitch));
        assert(!TTF_GetFontOutline(font->getTTF()));
        SDL_FreeSurface(a);
        SDL_FreeSurface(b);
    }
    using Clock=std::chrono::steady_clock;
    for (bool original : {true,false}) {
        auto start=Clock::now();
        for (int n=0;n<100;++n) for (auto* line : lines)
            SDL_FreeSurface(draw(hud,line,original));
        double us=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        std::printf("host seven lines %s %.1f us\n",original?"single":"paired",us/100);
    }
    Font::dumpCache();
    assert(cache.faces.empty() && cache.files.at("hud.ttf").expired());
    assert(Font::get("hud.ttf#28#2")->getOutlineTTF());
    Font::dumpCache();
    TTF_Quit();
    puts("PASS outlined, plain and fallback pixels, shared bytes, face cap and cleanup");
}
"""


def main():
    text = (UI / "Text.cpp").read_text()
    start = text.index("int outlineSize = font->getOutline();")
    end = text.index("if (!surf) {", start)
    body = text[start:end].replace("return;", "return nullptr;")
    with tempfile.TemporaryDirectory() as directory:
        out = Path(directory)
        (out / "ui").mkdir()
        for name in ("Font.hpp", "Font.cpp"):
            shutil.copyfile(UI / name, out / "ui" / name)
        shutil.copyfile(sys.argv[1], out / "hud.ttf")
        (out / "main.hpp").write_text(HEADER)
        (out / "test.cpp").write_text(TEST.replace("// TEXT_DRAW", body))
        subprocess.run(["cl", "/nologo", "/EHsc", "/O2", "/MD", "/std:c++17",
                        "/DBARONY_PS3", "/DEDITOR", "/I", str(ROOT),
                        "/I", str(DEPS / "include/SDL2"), "test.cpp",
                        str(DEPS / "lib/SDL2.lib"), str(DEPS / "lib/SDL2_ttf.lib")],
                       cwd=out, check=True)
        env = dict(os.environ, PATH=str(DEPS / "bin") + os.pathsep + os.environ["PATH"])
        subprocess.run([str(out / "test.exe")], cwd=out, env=env, check=True)


if __name__ == "__main__":
    main()
