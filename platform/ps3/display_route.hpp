#pragma once

namespace barony::render {

// A nested GUI pass pops and rebinds the main framebuffer. Keep its target
// fixed until the swap even if the user edited brightness in that GUI.
class DisplayRoute {
    bool active=false,backbuffer=false;
public:
    bool bind(bool sameSize,double gamma,bool forceOffscreen) {
        if(!active) {
            active=true;
            backbuffer=sameSize && gamma==1.0 && !forceOffscreen;
        }
        return backbuffer;
    }
    bool finish() {
        const bool direct=active && backbuffer;
        active=false;
        return direct;
    }
};

inline DisplayRoute displayRoute{};

} // namespace barony::render
