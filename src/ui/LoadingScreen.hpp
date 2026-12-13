#pragma once

#include "../main.hpp"

void createLoadingScreen(real_t progress);
void createLevelLoadScreen(real_t progress);
void updateLoadingScreen(real_t progress);
void doLoadingScreen();
void destroyLoadingScreen();

// Main-thread checkpoints for synchronous map work. They do not poll game
// events or touch the live GUI, which can be mid-rebuild during these calls.
#ifdef BARONY_PS3
void presentLevelTransition(int percent);
bool drawLevelTransitionFade();
#else
inline void presentLevelTransition(int) {}
inline bool drawLevelTransitionFade() { return false; }
#endif

extern Uint32 loadingticks;