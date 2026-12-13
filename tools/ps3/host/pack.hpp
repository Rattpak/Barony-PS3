#pragma once

#include "face_hotbar.hpp"
#include "src/interface/interface.hpp"
#include "src/ui/Frame.hpp"

namespace HostScenario {
// Exercise real inventory focus and consumption in the transition room.
// No equipment, inventory, cursor, player or simulation writes.
struct PackTest {
    bool enabled = false;
    const char* error = nullptr;
    Uint16 menu = 0, face = 0;
    unsigned moves = 0, reports = 0;
    Uint32 food = 0, shield = 0;
    int before = 0;
    int count() const {
        auto* item = food ? uidToItem(food) : nullptr;
        return item && item->type == FOOD_BREAD ? item->count : 0;
    }
    bool active() const { return enabled && stage != Stage::Idle && stage != Stage::Complete; }
    bool equipped() const { return stats[0] && stats[0]->shield && stats[0]->shield->uid == shield; }

    template<typename Log>
    bool update(Player& player, Log log) {
        if (!enabled || currentlevel != 5 || secretlevel || stage == Stage::Complete) return false;
        auto& bar = player.hotbar;
        auto& inv = player.inventoryUI;
        auto& st = *stats[0];
        ++reports;
        menu = face = 0;
        if (stage == Stage::Idle) {
            auto* item = uidToItem(bar.slots()[4].item);
            if (!item || item->type != WOODEN_SHIELD || !st.shield || st.shield != item)
                return fail("pack_no_shield");
            shield = item->uid;
            for (auto* n = st.inventory.first; n; n = n->next) {
                auto* i = static_cast<Item*>(n->element);
                if (i && i->type == FOOD_BREAD && i->identified && i->beatitude >= 0 && i->count == 1) {
                    food = i->uid;
                    break;
                }
            }
            if (!food || count() != 1) return fail("pack_no_bread");
            since = ticks;
            stage = Stage::Off;
            log("pack_ready");
            return true;
        }
        if (ticks - since > 10 * TICKS_PER_SECOND) {
            printlog("[pack] timeout stage=%d slot=%d,%d module=%d item=%d active=%d",
                int(stage), inv.getSelectedSlotX(), inv.getSelectedSlotY(),
                int(player.GUI.activeModule), count(), int(inv.isInteractable));
            return fail("pack_timeout");
        }
        if (stage == Stage::Off || stage == Stage::On) {
            if (bar.slots()[4].item != shield || !player.shootmode) return fail("pack_wrong_shield");
            if (hotbar.released && bar.faceMenuButtonHeld == Player::Hotbar_t::GROUP_NONE &&
                (stage == Stage::Off ? !st.shield : equipped())) {
                log(stage == Stage::Off ? "pack_removed" : "pack_restored");
                stage = stage == Stage::Off ? Stage::On : Stage::Open;
                hotbar = {};
                return true;
            }
            face = Uint16(hotbar.report(4, bar.faceMenuButtonHeld == Player::Hotbar_t::GROUP_MIDDLE,
                                       bar.current_hotbar));
            return true;
        }
        if (!equipped()) return fail("pack_equipment_changed");
        if (stage == Stage::Open || stage == Stage::Close) {
            if (player.shootmode == (stage == Stage::Close)) {
                if (stage == Stage::Open) {
                    log("pack_open");
                    stage = Stage::Move;
                } else {
                    log("pack_closed");
                    stage = Stage::Complete;
                }
            } else if (ticks - pressed > TICKS_PER_SECOND) {
                menu = 1; // Select
                pressed = ticks;
            }
            return true;
        }
        if (player.shootmode) return fail("pack_focus_lost");
        if (stage == Stage::Use) {
            if (!count() && st.HUNGER > before) {
                log("pack_ate");
                stage = Stage::Close;
                pressed = 0;
            }
            return true;
        }
        auto* bread = uidToItem(food);
        if (!bread || !count()) return fail("pack_lost_bread");
        if (!inv.isInteractable || player.GUI.activeModule != Player::GUI_t::MODULE_INVENTORY ||
            ticks - pressed < 6) return true;
        const int x = inv.getSelectedSlotX(), y = inv.getSelectedSlotY();
        if (y != bread->y || x != bread->x) {
            menu = y < bread->y ? 64 : y > bread->y ? 16 : x < bread->x ? 32 : 128;
            ++moves;
            pressed = ticks;
            return true;
        }
        auto* frame = inv.getInventorySlotFrame(x, y);
        if (!frame || frame->isDisabled() || !frame->capturesMouse()) return true;
        const auto prompts = getContextTooltipOptionsForItem(0, bread, inv.useItemDropdownOnGamepad, false);
        for (auto prompt : prompts) {
            if ((prompt == PROMPT_INTERACT || prompt == PROMPT_EAT || prompt == PROMPT_CONSUME) &&
                getContextMenuOptionBindingName(0, prompt) == "MenuConfirm") {
                before = st.HUNGER;
                log("pack_target");
                face = 64; // Cross
                stage = Stage::Use;
                return true;
            }
        }
        return fail("pack_wrong_prompt");
    }

private:
    enum class Stage { Idle, Off, On, Open, Move, Use, Close, Complete };
    Stage stage = Stage::Idle;
    FaceHotbar hotbar;
    Uint32 since = 0, pressed = 0;
    bool fail(const char* reason) { error = reason; return true; }
};
} // namespace HostScenario
