#pragma once

#include "src/draw.hpp"
#include "src/stat.hpp"
#include "src/ui/Text.hpp"
#include <cstdio>
#include <vector>

// Field.cpp measures each word with the active font, including its outline.
void reflowTextLine(std::string&, int, const char*, std::vector<std::string>&);
std::string formatSkillSheetEffects(int, int, std::string&, std::string&);

namespace barony::ui {
// Run on the HUD thread. Field::draw uses the localized string, font and
// both colors as the cache key. Rehydrate evicted pixels without retaining
// a Text pointer or changing the skill sheet's selection and layout.
template<class Sheet>
inline void warmSkillText(Sheet& data, int owner, const Stat* player) {
    if (data.skillEntries.empty()) return;
    constexpr auto label = "fonts/pixel_maz_multiline.ttf#16#2";
    constexpr auto gold = makeColor(201, 162, 100, 255);
    auto warm = [](const char* value, const char* font, Uint32 color) {
        if (!value || !*value) return;
        if (auto* line = Text::get(value, font, color, makeColor(0, 0, 0, 255)))
            (void)line->getSurf();
    };

    // Match the two columns in createSkillSheet and processSkillSheet.
    // A changed proficiency naturally selects a different key at draw time.
    for (int i = 0; i < NUMPROFICIENCIES && i < int(data.skillEntries.size()); ++i) {
        auto& entry = data.skillEntries[i];
        warm(entry.getSkillName(true).c_str(), label, data.defaultTextColor);
        if (!player || entry.skillId < 0 || entry.skillId >= NUMPROFICIENCIES) continue;
        const int level = player->getModifiedProficiency(entry.skillId);
        const auto color = level >= SKILL_LEVEL_LEGENDARY ? data.legendTextColor :
                           level >= SKILL_LEVEL_EXPERT ? data.expertTextColor :
                           level >= SKILL_LEVEL_BASIC ? data.noviceTextColor : data.defaultTextColor;
        char number[16];
        std::snprintf(number, sizeof number, "%d", level);
        warm(number, "fonts/pixelmix.ttf#16", color);
    }

    auto& initial = data.skillEntries.front();
    warm(initial.getSkillName().c_str(), "fonts/pixelmix.ttf#24#2", gold);
    for (int id : {5961, 5962}) warm(Language::get(id), label, makeColor(255, 255, 255, 255));
    for (int id : {4053, 4062, 4063}) warm(Language::get(id), "fonts/pixel_maz.ttf#32#2", gold);

    // The standard 480px panel has 16px gutters and an additional 18px
    // frame on each side of the legendary description. Cache the separate
    // lines Field::draw will request while sliding into view.
    auto paragraph = [&](const std::string& body, int width, Uint32 color) {
        size_t offset = 0;
        while (offset < body.size()) {
            const auto end = body.find('\n', offset);
            auto line = body.substr(offset, end - offset);
            std::vector<std::string> rows;
            reflowTextLine(line, width, label, rows);
            for (const auto& row : rows) warm(row.c_str(), label, color);
            if (end == std::string::npos) break;
            offset = end + 1;
        }
    };
    if (!player || initial.skillId < 0 || initial.skillId >= NUMPROFICIENCIES) return;
    const auto legend = player->getModifiedProficiency(initial.skillId) >= SKILL_LEVEL_LEGENDARY
        ? makeColor(230, 183, 20, 255) : gold;
    paragraph(initial.description, 448, 0xffffffff);
    paragraph(initial.legendaryDescription, 448 - 36, legend);
    warm(Language::get(4056), label, legend);
    for (auto& effect : initial.effects) {
        warm(effect.title.c_str(), label, gold);
        // Only the stock first page's static effects are purely functions
        // of proficiency. Leave live light readings to the visible sheet.
        if (initial.skillId == PRO_STEALTH && !effect.bAllowRealtimeUpdate) {
            auto value = formatSkillSheetEffects(owner, initial.skillId, effect.tag, effect.rawValue);
            warm(value.c_str(), label, gold);
        }
    }
}
} // namespace barony::ui
