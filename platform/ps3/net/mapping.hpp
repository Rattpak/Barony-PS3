#pragma once
#include <cstddef>
namespace barony::mapping {
// Main thread only. Deliberately omitted from persistent profile settings.
inline bool enabled = false;
void start(unsigned port);
void stop();
void shutdown();
void caption(char* text, size_t capacity, bool hidden, unsigned port);
}
