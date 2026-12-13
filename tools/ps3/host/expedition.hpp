#pragma once
#include "face_hotbar.hpp"
#include "src/game.hpp"
#include "src/items.hpp"
#include "src/magic/magic.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#ifndef BARONY_PS3_DEBUG_PROFILE
#include <cmath>
#include <ostream>
#endif

namespace HostScenario {
// Extended Windows and Debug PPU routes. Use the ordinary Cleric hotbar and issue
// DS3 reports, including shoulder modifiers. Never consume an item here.
struct Expedition {
    bool enabled = false, resumed = false;
    int role = CLASS_BARBARIAN;
    bool extended() const { return enabled || resumed; }
    const char* error = nullptr;
    unsigned casts = 0, potions = 0, reports = 0, scrolls = 0;
    int summonLevel = -1, detour = 0;
    bool fromSecret = false, portal = false;

    bool eligible(const Entity& e) const {
        if (e.flags[INVISIBLE]) return false;
        if (!secretlevel && currentlevel == 23) return e.behavior == &actCustomPortal;
        if (!secretlevel && currentlevel >= 21 && currentlevel <= 22)
            return e.behavior == &actPortal && e.portalNotSecret;
        const bool enter = detour && currentlevel == detour && !secretlevel;
        const bool deeper = secretlevel && (currentlevel == 6 || currentlevel == 19);
        const bool change = enter || (secretlevel && !deeper);
        if (e.behavior == &actLadder) return (e.skill[3] != 0) == change;
        return e.behavior == &actPortal && !e.portalNotSecret && change;
    }

    bool arrived(int from) const {
        if (fromSecret) {
            if (from == 6 || from == 19) return secretlevel && currentlevel == from + 1;
            return !secretlevel && currentlevel == from + int(from == 20);
        }
        return secretlevel == (detour && from == detour) && currentlevel == from + 1;
    }
    Uint16 button = 0;
    enum { L2 = 1, L1 = FaceHotbar::L1 };
    FaceHotbar face;
    enum class Stage { Learn, Select, Moving, Cast, Potion, Summon, Cloak };
    Stage stage = Stage::Learn;
    Uint32 since = 0, lastSpell = 0, focus = 0, focusing = 0;
    Uint32 lastProjectile = 0;
    unsigned spellReports = 0, reversedReports = 0, guardReports = 0, defending = 0;
    int mana = 0, count = 0, previous = 0;

    static int obstacleHealth(const Entity& e) {
        if (e.behavior == &actDoor && e.doorLocked && !e.doorStatus) return e.doorHealth;
        if (e.behavior == &actFurniture) return e.furnitureHealth;
        if (e.behavior == &actChest) return e.chestHealth;
        if (e.isDamageableCollider() && e.isColliderDamageableByMelee()) return e.colliderCurrentHP;
        return 0;
    }
#ifndef BARONY_PS3_DEBUG_PROFILE
    void fields(std::ostream& output) const {
        const auto* s = stats[0];
        output << ",\"guard_inputs\":" << guardReports << ",\"defending\":" << defending
               << ",\"casts\":" << casts << ",\"potions\":" << potions
               << ",\"confused_inputs\":" << reversedReports
               << ",\"spell_reports\":" << spellReports << ",\"last_projectile\":" << lastProjectile
               << ",\"scrolls\":" << scrolls << ",\"followers\":" << int(s && s->FOLLOWERS.first)
               << ",\"from_secret\":" << int(fromSecret) << ",\"portal\":" << int(portal)
               << ",\"hotbar_inputs\":" << reports << ",\"secret\":" << int(secretlevel)
               << ",\"mana\":" << (s ? s->MP : -1) << ",\"hunger\":" << (s ? s->HUNGER : -1)
               << ",\"experience_level\":" << (s ? s->LVL : -1)
               << ",\"invisible\":" << (s ? int(s->getEffectActive(EFF_INVISIBLE)) : 0)
               << ",\"regenerating\":" << (s ? int(s->getEffectActive(EFF_TROLLS_BLOOD)) : 0);
    }

#endif
    // Check the current map directly without invoking the game's line tracer,
    // which stores a global hit record used by live interactions.
    static bool visible(const Entity& actor, const Entity& target, double distance) {
        const int steps = int(distance / 3.0);
        for (int i = 1; i < steps; ++i) {
            const int x = int((actor.x + (target.x - actor.x) * i / steps) / 16);
            const int y = int((actor.y + (target.y - actor.y) * i / steps) / 16);
            if (x < 0 || y < 0 || x >= int(map.width) || y >= int(map.height) ||
                map.tiles[(x * map.height + y) * MAPLAYERS + OBSTACLELAYER]) return false;
        }
        return true;
    }

    const Entity* threat(const Entity& actor) {
        const Entity* foe = nullptr;
        double closest = 144;
        for (auto* node = map.creatures ? map.creatures->first : nullptr; node; node = node->next) {
            auto* e = static_cast<Entity*>(node->element);
            if (!e || e->behavior != &actMonster || e->flags[INVISIBLE] || e->flags[PASSABLE] ||
                Uint32(e->monsterTarget) != actor.getUID() || e->monsterAllyIndex >= 0) continue;
            const double dx = e->x - actor.x, dy = e->y - actor.y;
            const double distance = std::sqrt(dx * dx + dy * dy);
            if (distance >= closest || !visible(actor, *e, distance)) continue;
            foe = e;
            closest = distance;
        }
        const auto uid = foe ? foe->getUID() : 0;
        if (focus != uid) {
            focus = uid;
            focusing = ticks;
            printlog("[expedition] tick=%u threat=%u distance=%.1f", unsigned(ticks), unsigned(uid), closest);
        }
        return ticks - focusing < 6 * TICKS_PER_SECOND ? foe : nullptr;
    }

    bool cast(double error) {
        if (ticks - lastSpell > 34 && std::abs(error) < .12) {
            lastSpell = ticks;
            ++spellReports;
        }
        return spellReports && ticks - lastSpell < 4;
    }

    bool update(Player& player, bool earlyAllies) {
        button = 0;
        const auto& s = *stats[0];
        if (s.defending) ++defending;
        const bool stealth = client_classes[0] == CLASS_NINJA;
        const bool wizard = client_classes[0] == CLASS_WIZARD;
        // Spell animation spends mana incrementally. Count only observed
        // projectiles belonging to the player, once each.
        if (wizard && spellReports && ticks - lastSpell < 3 * TICKS_PER_SECOND) {
            for (auto* n = map.entities->first; n; n = n->next) {
                const auto* e = static_cast<Entity*>(n->element);
                if (!e || e->behavior != &actMagicMissile || e->parent != player.entity->getUID() ||
                    e->getUID() <= lastProjectile) continue;
                lastProjectile = e->getUID();
                ++casts;
                printlog("[expedition] tick=%u projectile=%u mana=%d", unsigned(ticks),
                         unsigned(lastProjectile), s.MP);
            }
        }
        if ((resumed || stealth) && !reports && stage == Stage::Learn) stage = Stage::Moving;
        const auto* scroll = uidToItem(player.hotbar.slots()[0].item);
        const int reserve = scroll && scroll->type == SCROLL_SUMMON ? scroll->count : 0;
        const auto* potion = uidToItem(player.hotbar.slots()[2].item);
        const int bookSlot = wizard ? 4 : 5;
        const auto* spell = uidToItem(player.hotbar.slots()[bookSlot].item);
        const int remaining = potion && potion->type == (wizard ? POTION_RESTOREMAGIC : POTION_HEALING)
            ? potion->count : 0;
        auto* selected = player.magic.selectedSpell();
        if (s.HP != previous) {
            printlog("[expedition] tick=%u level=%d HP=%d/%d MP=%d hunger=%d potions=%d regen=%d character=%d",
                unsigned(ticks), currentlevel, s.HP, s.MAXHP, s.MP, s.HUNGER, remaining,
                int(s.getEffectActive(EFF_TROLLS_BLOOD)), s.LVL);
            previous = s.HP;
        }
        if (stage == Stage::Moving) {
            if (wizard) {
                if (s.MP >= 10 || !remaining) return false;
                count = remaining;
                stage = Stage::Potion;
            } else if (stealth) {
                if (currentlevel < 16 || !potion || potion->type != POTION_INVISIBILITY || potions ||
                    s.getEffectActive(EFF_INVISIBLE)) return false;
                stage = Stage::Cloak;
            } else if (s.HP <= (currentlevel >= 16 ? s.MAXHP * 2 / 3 : s.MAXHP / 2) && remaining) {
                count = remaining;
                stage = Stage::Potion;
            } else if (reserve && summonLevel != currentlevel && (
                       currentlevel >= 16 || (earlyAllies && !resumed && !s.FOLLOWERS.first &&
                       ((reserve == 3 && currentlevel >= 1) || (reserve >= 2 && currentlevel >= 6))))) {
                // On a fresh boss route, build leadership and experience
                // alongside allies in the mines and swamps. Keep the last
                // scroll in reserve until the ruins.
                count = reserve;
                summonLevel = currentlevel;
                stage = Stage::Summon;
            } else if (!s.getEffectActive(EFF_TROLLS_BLOOD) && s.MP >= 25 &&
                       selected && selected->ID == SPELL_TROLLS_BLOOD &&
                       s.HP < s.MAXHP && ticks - lastSpell > 4 * TICKS_PER_SECOND &&
                       (currentlevel < 16 || !threat(*player.entity))) {
                mana = s.MP;
                stage = Stage::Cast;
            } else return false;
            since = ticks;
        }
        if (!since) since = ticks;
        ++reports;
        const auto age = ticks - since;
        if (stage == Stage::Cast) {
            if (age < 3) button = L1;
            if (s.getEffectActive(EFF_TROLLS_BLOOD)) {
                ++casts;
                lastSpell = ticks;
                printlog("[expedition] regeneration active, mana=%d->%d", mana, s.MP);
                stage = Stage::Moving;
            } else if (age > 2 * TICKS_PER_SECOND) {
                printlog("[expedition] no regeneration yet, mana=%d->%d", mana, s.MP);
                lastSpell = ticks;
                stage = Stage::Moving;
            }
            return true;
        }
        const bool left = stage == Stage::Potion || stage == Stage::Summon || stage == Stage::Cloak;
        const auto group = left ? Player::Hotbar_t::GROUP_LEFT : Player::Hotbar_t::GROUP_MIDDLE;
        const int slot = left ? (stage == Stage::Summon ? 0 : 2) : bookSlot;
        const auto held = player.hotbar.faceMenuButtonHeld;
        const int cursor = player.hotbar.current_hotbar;
        const bool done = stage == Stage::Cloak ? s.getEffectActive(EFF_INVISIBLE) != 0 :
            stage == Stage::Summon ? reserve == count - 1 :
            stage == Stage::Potion ? remaining == count - 1 :
            stage == Stage::Learn ? spell && spell->type == SPELL_ITEM :
            selected && selected->ID == (wizard ? SPELL_FIREBALL : SPELL_TROLLS_BLOOD);
        if (face.released && held == Player::Hotbar_t::GROUP_NONE && done) {
            printlog("[expedition] tick=%u applied stage=%d slot=%d age=%u item=%d",
                unsigned(ticks), int(stage), cursor, unsigned(age), spell ? int(spell->type) : -1);
            if (stage == Stage::Cloak || stage == Stage::Potion) ++potions;
            if (stage == Stage::Summon) {
                printlog("[expedition] summoned level=%d scrolls=%d->%d followers=%d",
                    currentlevel, count, reserve, int(s.FOLLOWERS.first != nullptr));
                ++scrolls;
            }
            stage = stage == Stage::Learn ? Stage::Select : Stage::Moving;
            face = {};
            since = ticks;
        } else if (age > 3 * TICKS_PER_SECOND) {
            printlog("[expedition] timeout stage=%d slot=%d want=%d held=%d released=%d item=%d",
                int(stage), cursor, slot, int(held), int(face.released), spell ? int(spell->type) : -1);
            error = stage == Stage::Cloak ? "expedition_cloak" :
                stage == Stage::Summon ? "expedition_scroll" :
                stage == Stage::Potion ? "expedition_potion" :
                stage == Stage::Learn ? "expedition_book" : "expedition_select";
        } else {
            button = Uint16(face.report(slot, held == group, cursor));
        }
        return true;
    }
};
} // namespace HostScenario
