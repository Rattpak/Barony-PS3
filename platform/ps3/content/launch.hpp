#pragma once
#include "content.hpp"
#include "standalone.hpp"

namespace barony::content {
inline constexpr char packagedIndex[]="/dev_hdd0/game/BNYPS3001/USRDIR/Barony.manifest";

// Only a legacy install needs a separate game-data record. Probe an actual
// asset so the packaged index alone can never select an empty directory.
template<class Legacy, class Open>
const char* selectRoot(bool titleAllowed,Legacy legacy,Open open) {
    const auto present=[&](const char* root) {
        return bool(open(std::string(root)+"maps/levels.txt"));
    };
    if(titleAllowed && present(titleRoot)) return titleRoot;
    if(const auto* root=legacy(); root && present(root)) return root;
    if(present(usbRoot)) return usbRoot;
    return titleAllowed ? titleRoot : usbRoot;
}

template<class Open>
File openIndex(bool titleAllowed,const char* root,Open open) {
    if(titleAllowed) {
        if(auto f=open(packagedIndex)) return f;
    }
    // Retain previously provisioned data with old, unbundled packages.
    return open(std::string(root)+"Barony.manifest");
}

// A raw Steam copy has no completion marker. Check each supplied folder
// and the five loose files before starting the game. Full hashing remains
// opt-in so a normal boot does not read the entire game.
template<class Open>
const char* missingInput(const char* root,Open open) {
    for(const auto* name:{"gamecontrollerdb.txt","npcnames-female.txt","npcnames-male.txt",
            "playernames-female.txt","playernames-male.txt","books/A Brief Survey of Goblins.txt",
            "data/HUD_settings.json","fonts/kongtext.ttf","images/tiles.txt","items/items.json",
            "lang/en.txt","models/models.txt","music/intro.ogg","sound/sounds.txt",
            "themes/merry/preview.png","themes/scarony/preview.png"}) {
        auto file=open(std::string(root)+name);
        if(!file || std::fgetc(file.get())==EOF) return name;
    }
    return nullptr;
}
} // namespace barony::content
