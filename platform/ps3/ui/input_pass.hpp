#pragma once

namespace barony::ui {
// A single UI pass processes the same input sample throughout a HUD tree.
// Use its timestamp for idle widgets. Hovering and editing stay live.
struct InputPass {
    inline static unsigned time = 0;
    const unsigned previous = time;
    explicit InputPass(unsigned now) { time = now; }
    ~InputPass() { time = previous; }
};
}
