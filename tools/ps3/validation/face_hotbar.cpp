#include "../host/face_hotbar.hpp"
#include <cassert>

int main() {
    using Pad = HostScenario::FaceHotbar;
    Pad cleric;
    // The hotbar opened at t29 then skipped across the
    // old R1 window on a slow HUD frame. The center slot is a shield.
    assert(cleric.report(5, false, 0) == Pad::Triangle);
    assert(cleric.report(5, false, 4) == Pad::Triangle);
    assert(cleric.report(5, true, 4) == (Pad::Triangle | Pad::R1));
    assert(cleric.report(5, true, 4) == Pad::Triangle);
    assert(cleric.report(5, true, 4) == (Pad::Triangle | Pad::R1));
    assert(!cleric.released);
    assert(cleric.report(5, true, 5) == 0 && cleric.released);
    assert(cleric.report(5, false, 4) == 0);

    Pad wizard, potion, scroll;
    assert(wizard.report(4, false, 4) == Pad::Triangle);
    assert(wizard.report(4, true, 4) == 0 && wizard.released);
    assert(potion.report(2, false, 1) == Pad::Square);
    assert(potion.report(2, true, 1) == (Pad::Square | Pad::R1));
    assert(potion.report(2, true, 2) == 0 && potion.released);
    assert(scroll.report(0, false, 0) == Pad::Square);
    assert(scroll.report(0, true, 1) == (Pad::Square | Pad::L1));
    assert(scroll.report(0, true, 0) == 0 && scroll.released);
}
