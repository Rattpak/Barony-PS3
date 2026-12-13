#pragma once
namespace HostScenario {
    bool begin();
    void afterFrame();
#ifdef BARONY_PS3_DEBUG_PROFILE
    // Return true while the measured quiet gameplay interval continues.
    bool holdQuiet();
#endif
}
