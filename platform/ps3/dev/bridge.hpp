#pragma once

namespace barony::dev {
// Lifecycle belongs to the application thread, never a loading task.
void start();
void stop();
void beforePresent();
void frame();
void dispatch();
// printlog may also run on a loader thread.
void logLine(const char* message);
}
