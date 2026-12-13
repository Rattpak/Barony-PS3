#pragma once

#include "src/ui/Image.hpp"
#include <string>

namespace barony::ui {
// Called on the render thread as the HUD is built. The first interaction
// should only have to update the prompt text and draw its images. Keep the
// same unprefixed sampler keys as the tooltip, including any user rebinding.
inline void warmInteractionPrompt(const std::string& pressed, const std::string& released) {
    for (const char* path : {"images/system/selectedcursor.png", pressed.c_str(), released.c_str()}) {
        // Hidden glyphs have an empty path. Existing wrappers may be cold
        // after a level change, so ask for their pixels without retaining them.
        if (auto* image = Image::get(path)) (void)image->getSurf();
    }
}
// Use exactly the sampler keys consumed by the world item tooltip,
// default 1080p damage flash and enemy health display. Player-specific
// item art stays demand loaded. No extra lifetime beyond the normal LRU.
inline constexpr const char* commonFeedback[] = {
    "*#images/ui/Inventory/tooltips/Hover_TL00.png",
    "*#images/ui/Inventory/tooltips/Hover_T00.png",
    "*#images/ui/Inventory/tooltips/Hover_TR00.png",
    // A wrapped item name uses the taller header, even in the world HUD.
    "*#images/ui/Inventory/tooltips/Hover_TL00_2x.png",
    "*#images/ui/Inventory/tooltips/Hover_T00_2x.png",
    "*#images/ui/Inventory/tooltips/Hover_TR00_2x.png",
    "*#images/ui/Inventory/tooltips/Hover_L00.png",
    "*#images/ui/Inventory/tooltips/Hover_C00.png",
    "*#images/ui/Inventory/tooltips/Hover_R00.png",
    "*#images/ui/Inventory/tooltips/Hover_BL01_NoPrompt.png",
    "*#images/ui/Inventory/tooltips/Hover_B00_NoPrompt.png",
    "*#images/ui/Inventory/tooltips/Hover_BR01_NoPrompt.png",
    "images/ui/HUD/hotbar/HUD_Quickbar_Slot_Box_02.png",
    "*#images/ui/HUD/hotbar/HUD_Quickbar_Slot_Box_Overlay_App01.png",
    "images/ui/Inventory/tooltips/Unidentified_Icon.png",
    "images/ui/Inventory/tooltips/HUD_Tooltip_Icon_WGT_00.png",
    "images/ui/Inventory/tooltips/HUD_Tooltip_Icon_Money_00.png",
    // HUD_settings.json uses point sampling and clamp. Unprefixed keys
    // create different textures and make the first hit read the files again.
    "*#images/ui/HUD/indicators/damageB_3x.png",
    "*#images/ui/HUD/indicators/damage_3x.png",
    "*#images/ui/HUD/indicators/damage_blocked_3x.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Back_Body_01.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Back_Cap_01.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_DMG_Body_01.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_DMG_Cap_01.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Fill_Body_00.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Fill_Cap_00.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Face4_00.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Face3_00.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Face2_00.png",
    "*#images/ui/HUD/enemybar/HUD_EnemyHP_Face1_00.png",
    // Damage flashes step through these frames over consecutive ticks.
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPBot_01.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPMid_01.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPEnd_F01.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPBot_02.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPMid_02.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPEnd_F02.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPBot_03.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPMid_03.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPEnd_F03.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_HPEnd_F04.png",
    "*images/ui/HUD/statusfx/bleed.png",
    // Common skill-up backgrounds. The skill entries supply the foregrounds.
    "#*images/ui/SkillSheet/UI_Skills_Icons_BG00_00.png",
    "#*images/ui/SkillSheet/UI_Skills_Icons_BG20_00.png",
    "*images/ui/HUD/HUD_SkillUp_BG_00.png",
    "*images/ui/HUD/HUD_SkillUp_BG20_00.png",
    // The menu cache can be evicted on entering the dungeon. Widget
    // selectors use different keys from the HUD interaction prompts.
    "*images/ui/Main Menus/Selector_TL.png",
    "*images/ui/Main Menus/Selector_TR.png",
    "*images/ui/Main Menus/Selector_BL.png",
    "*images/ui/Main Menus/Selector_BR.png",
    "*images/ui/Glyphs/G_PS_X_Press00.png",
    "*images/ui/Glyphs/G_PS_X00.png",
    // First frame of MainMenu::openGameoverWindow in a normal solo run.
    // Only the background requests point sampling. Leave custom runs,
    // ghost controls and alternate button states on the ordinary load path.
    "*images/ui/GameOver/UI_GameOver_BG_02E.png",
    "images/ui/GameOver/UI_GameOver_Button_Quit_02.png",
    "images/ui/GameOver/UI_GameOver_Button_Lobby_02.png",
    "images/ui/GameOver/UI_GameOver_Button_Restart_02.png",
};

inline void warmFeedback() {
    for (const auto* path : commonFeedback) {
        if (auto* image = Image::get(path)) (void)image->getSurf();
    }
}

// Prefetching the PNG file alone still leaves decoding and uploading the
// large panels on the first few frames of the slide. Resolve the default
// full-size sheet during HUD creation, with the widget's sampler flags.
inline constexpr const char* skillPanels[] = {
    "*#images/ui/SkillSheet/UI_Skills_Window_Left_04.png",
    "*#images/ui/SkillSheet/UI_Skills_Window_Right_04.png",
    "*#images/ui/SkillSheet/UI_Skills_Full_480x500.png",
    "*#images/ui/SkillSheet/UI_Skills_Separator_00.png",
    "*#images/ui/SkillSheet/UI_Skills_Eff_Full_88x28.png",
    "*#images/ui/SkillSheet/UI_Skills_LegendBox_Full_448x58.png",
    "*#images/ui/SkillSheet/UI_Skills_SkillSelector100_01.png",
    "*#images/ui/SkillSheet/UI_Skills_SkillSelector100R_01.png",
    "*#images/ui/SkillSheet/UI_Skills_Desc_Full_448x88.png",
    "*#images/ui/SkillSheet/UI_Skills_Desc_Full_448x68.png",
    "*#images/ui/SkillSheet/UI_Skills_Desc_Full_448x48.png",
    "*#images/ui/SkillSheet/UI_Skills_Desc_Full_448x28.png",
};

template<class Sheet, class Bindings>
inline void warmSkillArt(const Sheet& sheet, const Bindings& bindings,
                         const std::string& left, const std::string& right) {
    const auto warm = [](const char* key) {
        if (key && *key) {
            if (auto* image = Image::get(key)) (void)image->getSurf();
        }
    };
    for (const auto* key : skillPanels) warm(key);
    warm(("*#images/ui/SkillSheet/Icons2/UI_Skills_Left_Full_" + left + ".png").c_str());
    warm(("*#images/ui/SkillSheet/Icons2/UI_Skills_Right_Full_" + right + ".png").c_str());
    for (const auto& skill : sheet.skillEntries) warm(skill.statIconPath.c_str());
    warm(sheet.iconBgPathExpert.c_str());
    warm(sheet.iconBgPathLegend.c_str());
    warm(sheet.iconBgSelectedPathDefault.c_str());
    warm(sheet.iconBgSelectedPathNovice.c_str());
    warm(sheet.iconBgSelectedPathExpert.c_str());
    warm(sheet.iconBgSelectedPathLegend.c_str());
    warm(bindings.getGlyphPathForBinding("MenuCancel").c_str());
    warm(bindings.getGlyphPathForBinding("MenuScrollDown").c_str());
}

// First spell learn, mana use and skill gain can each request several
// new images on adjacent frames. Preserve the exact sampler prefix of
// each HUD widget. All these surfaces remain eligible for normal eviction.
inline constexpr const char* spellFeedback[] = {
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPBot_01.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPMid_01.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F01.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPBot_02.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPMid_02.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F02.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPBot_03.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPMid_03.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F03.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F04.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F00.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F00b.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F00c.png",
    "*#images/ui/HUD/hpmpbars/HUD_Bars_MPEnd_F00d.png",
    "*#images/ui/HUD/xpbar/HUD_Exp_SandCap_00a.png",
    "*#images/ui/HUD/xpbar/HUD_Exp_SandCap_00b.png",
    "*#images/ui/HUD/xpbar/HUD_Exp_SandCap_00c.png",
    "*#images/ui/HUD/xpbar/HUD_Exp_SandCap_00d.png",
    "#*images/ui/HUD/HUD_NewSpell_Border_00.png",
    "*images/ui/HUD/HUD_NewSpell_BG_00.png",
    "#*images/ui/HUD/HUD_NewSpell_BG_Cap_00.png",
    "*#images/ui/HUD/HUD_NewSpell_Gleam_00.png",
    "*#images/ui/HUD/HUD_NewSpell_Gleam_01.png",
    "*#images/ui/HUD/HUD_NewSpell_Gleam_02.png",
    "*#images/ui/HUD/HUD_NewSpell_Gleam_03.png",
    "*#images/ui/HUD/HUD_NewSpell_Gleam_04.png",
    "*#images/ui/Inventory/tooltips/Hover_T00_TitleOnly.png",
    "*#images/ui/Inventory/tooltips/Hover_TL00_TitleOnly.png",
    "*#images/ui/Inventory/tooltips/Hover_TR00_TitleOnly.png",
    "*#images/ui/Inventory/Selector_TL.png",
    "*#images/ui/Inventory/Selector_TR.png",
    "*#images/ui/Inventory/Selector_BL.png",
    "*#images/ui/Inventory/Selector_BR.png",
    "images/ui/Inventory/tooltips/spell_levelup.png",
    "images/ui/Inventory/tooltips/ExclamationAnim00.png",
    "images/ui/Inventory/tooltips/ExclamationAnim01.png",
    "images/ui/Inventory/tooltips/ExclamationAnim02.png",
    "*#images/ui/Shop/Button_X_00.png",
};

template<class Skills, class Bindings>
inline void warmCombatFeedback(const Skills& skills, const Bindings& bindings) {
    const auto warm = [](const char* key) {
        if (auto* image = Image::get(key)) (void)image->getSurf();
    };
    for (const auto* path : spellFeedback) warm(path);
    // Use the live skill definitions and player bindings. Leave legendary
    // variants and spell-specific item art on their normal demand path.
    for (const auto& skill : skills) warm(skill.skillIconPath.c_str());
    warm(bindings.getGlyphPathForBinding("Interact Tooltip Next", false).c_str());
    warm(bindings.getGlyphPathForBinding("Interact Tooltip Next", true).c_str());
    warm(bindings.getGlyphPathForBinding("Hotbar Up / Select", true).c_str());
}
} // namespace barony::ui
