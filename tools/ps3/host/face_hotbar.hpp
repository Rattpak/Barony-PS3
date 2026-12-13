#pragma once

namespace HostScenario {
// The game applies a face-menu selection on release. Several simulation
// ticks can pass between controller reports, especially on the first HUD
// draw. Wait for the menu and selected slot rather than a tick deadline.
struct FaceHotbar {
    enum { L1 = 4, R1 = 8, Triangle = 16, Square = 128 };
    bool modifier = false, released = false;

    unsigned report(int target, bool groupHeld, int slot) {
        if (released) return 0;
        const unsigned face = target < 3 ? Square : Triangle;
        if (!groupHeld) {
            modifier = false;
            return face;
        }
        if (slot != target) {
            // Retry a missed shoulder press after one neutral shoulder
            // sample. Keep the face button down throughout.
            modifier = !modifier;
            return modifier ? face | (slot < target ? R1 : L1) : face;
        }
        released = true;
        return 0;
    }
};
} // namespace HostScenario
