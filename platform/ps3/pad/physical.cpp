// Passive Debug observer. No simulated reports, menu activation or captures.
#include "src/main.hpp"
#include "src/game.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include "src/entity.hpp"
#include "src/input.hpp"
#include "src/ui/MainMenu.hpp"
#include "physical.hpp"
#include "../game.hpp"
#include <cstdio>

namespace barony::pad {
namespace {
struct Snapshot {
    unsigned mask, port, generation, controls;
    int menu, playing, level, secret, paused, inventory, shop, hp, mp, items, weapon, x, y;
    bool changed(const Snapshot& b) const {
        return mask != b.mask || port != b.port || generation != b.generation ||
            controls != b.controls || menu != b.menu || playing != b.playing ||
            level != b.level || secret != b.secret || paused != b.paused ||
            inventory != b.inventory || shop != b.shop || hp != b.hp || mp != b.mp ||
            items != b.items || weapon != b.weapon;
    }
};

unsigned controls(SDL_GameController* device) {
    auto down = [device](SDL_GameControllerButton button) {
        return SDL_GameControllerGetButton(device,button) != 0;
    };
    auto moved = [device](SDL_GameControllerAxis axis) {
        const int value = SDL_GameControllerGetAxis(device,axis);
        return value > 10000 || value < -10000;
    };
    return unsigned(moved(SDL_CONTROLLER_AXIS_LEFTX) || moved(SDL_CONTROLLER_AXIS_LEFTY))
        | (unsigned(moved(SDL_CONTROLLER_AXIS_RIGHTX) || moved(SDL_CONTROLLER_AXIS_RIGHTY)) << 1)
        | (unsigned(down(SDL_CONTROLLER_BUTTON_A)) << 2)
        | (unsigned(down(SDL_CONTROLLER_BUTTON_BACK)) << 3)
        | (unsigned(down(SDL_CONTROLLER_BUTTON_START)) << 4)
        | (unsigned(down(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) << 5)
        | (unsigned(SDL_GameControllerGetAxis(device,SDL_CONTROLLER_AXIS_TRIGGERRIGHT)>10000) << 6);
}
}

void observePlay() {
    static Snapshot previous[MAXPLAYERS]{};
    static unsigned frame=0;
    if(loading) return;
    ++frame;
    const auto mask=presentPorts();
    for(int seat=0;seat<MAXPLAYERS;++seat) {
        auto input=inputs.hasController(seat)?inputs.getController(seat):nullptr;
        auto device=input?input->getControllerDevice():nullptr;
        const Attachment id=attachedTo(device);
        auto player=players[seat];
        auto stat=stats[seat];
        const bool local=player && player->isLocalPlayer();
        const bool world=!intro && local && player->entity && stat;
        const auto& last=previous[seat];
        if(seat && !id.port && !last.port && !world && !last.playing) continue;
        Snapshot state{};
        state.mask=mask;
        state.port=id.port;
        state.generation=id.generation;
        state.menu=intro;
        state.playing=world;
        state.paused=gamePaused;
        state.level=-1;
        state.weapon=-1;
        if(world) {
            if(id.port) state.controls=controls(device);
            state.level=currentlevel;
            state.secret=secretlevel;
            state.inventory=!player->shootmode && player->gui_mode==GUI_MODE_INVENTORY;
            state.shop=player->shopGUI.bOpen;
            state.hp=stat->HP;
            state.mp=stat->MP;
            state.items=list_Size(&stat->inventory);
            state.weapon=stat->weapon ? int(stat->weapon->type) : -1;
            state.x=int(player->entity->x*16);
            state.y=int(player->entity->y*16);
        }
        if(frame==1 || frame%30==0 || state.changed(last)) {
            char detail[300];
            const int n=std::snprintf(detail,sizeof detail,
                "event=ds3 f=%u seat=%d pads=%u port=%u gen=%u controls=%u menu=%d play=%d level=%d s=%d "
                "pause=%d inv=%d shop=%d hp=%d mp=%d items=%d weapon=%d x16=%d y16=%d",
                frame,seat,state.mask,state.port,state.generation,state.controls,state.menu,state.playing,
                state.level,state.secret,state.paused,state.inventory,state.shop,state.hp,state.mp,
                state.items,state.weapon,state.x,state.y);
            if(n>0 && unsigned(n)<sizeof detail) platform::milestone("progress",true,detail);
            else platform::milestone("physical_report",false,"observer overflow");
        }
        previous[seat]=state;
    }
}
}
