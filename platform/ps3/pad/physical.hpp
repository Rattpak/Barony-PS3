#pragma once
#ifdef BARONY_PS3_DEBUG_PROFILE
#include <SDL.h>

namespace barony::pad {
// Only libio-backed ports have an attachment number. The scripted driver
// has its own virtual devices and never enters the physical observer.
struct Attachment {
    unsigned port = 0, generation = 0;
};
Attachment attachedTo(SDL_GameController* controller);
unsigned presentPorts();
void observePlay();
}
#endif
