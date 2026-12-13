#pragma once

#include "src/ui/Image.hpp"

namespace barony::ui {
// Same keys (including sampler flags) as MainMenu, Widget and the default
// pad. Image resolves the active theme and owns all surfaces and textures.
class MenuWarmup {
    static constexpr const char* common[] = {
        "*images/system/title.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateTop_01.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateBot_01.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateBL_01.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateBR_01.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateTop_GlowPink_01B.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateBot_GlowPink_01B.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateBL_GlowPink_01B.png",
        "images/ui/Main Menus/Title/UI_Title_Surround_GateBR_GlowPink_01B.png",
        "images/ui/Main Menus/Title/UI_Title_GradLight_Pink_01.png",
        "images/ui/Main Menus/Title/UI_Title_Text_PressToStart_Gold_01.png",
        "*images/ui/Glyphs/G_PS_X00.png",
        "*images/ui/Glyphs/G_PS_X_Press00.png",
        "*images/ui/Main Menus/UI_Pointer_Spear00.png",
        "images/ui/BackButton/UI_ButtonBack_base.png",
        "*#images/ui/Main Menus/Main/UI_MainMenu_SelectorBar00.png",
        "*images/ui/Glyphs/G_PS_O_Press00.png",
        "*images/ui/Main Menus/Selector_TL.png",
        "*images/ui/Main Menus/Selector_TR.png",
        "*images/ui/Main Menus/Selector_BL.png",
        "*images/ui/Main Menus/Selector_BR.png",
        "*images/ui/Glyphs/G_PS_O00.png",
        // A new profile shows a tutorial choice in the first menu frame.
        "*#images/ui/Main Menus/Disconnect/UI_Disconnect_Window00.png",
        "*images/ui/Main Menus/Disconnect/UI_Disconnect_Button_GoBackHigh00.png",
        "*images/ui/Main Menus/Disconnect/UI_Disconnect_Button_GoBack00.png",
        // Either Continue or New is selected on first opening Play.
        "*images/ui/Main Menus/Play/UI_PlayGame_Window_02.png",
        "*images/ui/Main Menus/Play/UI_PlayMenu_Button_HallofTrials00.png",
        "*images/ui/Main Menus/Play/UI_PlayMenu_Button_ContinueA00.png",
        "*images/ui/Main Menus/Play/UI_PlayMenu_NewB00.png",
        "*images/ui/Main Menus/Play/UI_PlayMenu_Button_ContinueB00.png",
        "*images/ui/Main Menus/Play/UI_PlayMenu_NewA00.png",
    };
    static constexpr unsigned baseCount = sizeof(common) / sizeof(common[0]);
    const char* banner;
    unsigned next = 0, loaded = 0;
    std::uint32_t touched = 0;

    const char* key(unsigned i) const { return i < baseCount ? common[i] : banner; }
public:
    explicit MenuWarmup(const char* seasonalBanner) : banner(seasonalBanner) {}
    unsigned count() const { return baseCount + (banner != nullptr); }
    unsigned ready() const { return loaded; }
    bool done() const { return next == count(); }

    // Render thread only. Introduce at most one new texture between loading
    // pumps. The spinning boulders exceed the warm cache, so touch the small
    // menu set once per frame until handoff. Retain no borrowed pointers.
    void step() {
        if (touched != images.epoch()) {
            touched = images.epoch();
            for (unsigned i = 0; i < next; ++i) (void)Image::get(key(i));
        }
        if (!done()) {
            auto* image = Image::get(key(next++));
            if (image && image->getTexID()) ++loaded;
        }
    }
};
} // namespace barony::ui
