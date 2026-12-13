#pragma once

namespace barony::pad {
// Main thread only. SDL events must be available before init().
bool init();
void pump();
void shutdown();
} // namespace barony::pad
