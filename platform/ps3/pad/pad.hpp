#pragma once

namespace barony::pad {
// Main thread only. SDL events must be available before init().
bool init();
void pump();
void shutdown();
bool keyboardActive();
bool keyboardPrompts(int player);
} // namespace barony::pad
