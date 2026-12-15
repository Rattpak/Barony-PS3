#pragma once
#include <cstdint>

namespace barony::simulation {

// The world UI and entity lists share one pass. A behavior can delete
// entities, restart the scan or mark a new summon as already processed.
// Keep these marks until the same point where both lists used to be reset.
template<class Counter = std::uint32_t>
class BehaviorMark {
    inline static Counter pass = 1;
    Counter stamp = 0;

public:
    explicit operator bool() const { return stamp == pass; }
    BehaviorMark& operator=(bool value) {
        stamp = value ? pass : 0;
        return *this;
    }

    // Before reusing pass 1, clear all surviving stamps. Zero denotes an
    // unmarked entity, including one created in the middle of a traversal.
    [[nodiscard]] static bool finishPassNeedsClear() {
        if (++pass) return false;
        pass = 1;
        return true;
    }
};

// Velocities and accelerations are integrated only on the current state.
// Both snapshots keep all six positions and never participate in physics.
struct EntityPose {
    struct Axis { double position = 0; };
    Axis x, y, z, yaw, pitch, roll;

    template<class States>
    void capture(const States& value) {
        x.position = value.x.position;
        y.position = value.y.position;
        z.position = value.z.position;
        yaw.position = value.yaw.position;
        pitch.position = value.pitch.position;
        roll.position = value.roll.position;
    }

    template<class States>
    void blendTranslation(const States& current, const EntityPose& previous, double alpha) {
        const auto blend = [alpha](double first, double last) {
#ifdef __PPU__
            // The original PPU blend rounds the previous product first,
            // then fuses the current product and sum in a single fmadd.
            return __builtin_fma(alpha, last, (1.0 - alpha) * first);
#else
            return last * alpha + first * (1.0 - alpha);
#endif
        };
        x.position = blend(previous.x.position, current.x.position);
        y.position = blend(previous.y.position, current.y.position);
        z.position = blend(previous.z.position, current.z.position);
    }
};

}
