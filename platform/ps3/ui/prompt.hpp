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
    "images/ui/HUD/indicators/damageB_3x.png",
    "images/ui/HUD/indicators/damage_3x.png",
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
};

inline void warmFeedback() {
    for (const auto* path : commonFeedback) {
        if (auto* image = Image::get(path)) (void)image->getSurf();
    }
}
} // namespace barony::ui
