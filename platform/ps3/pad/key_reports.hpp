#pragma once

#include "controller.hpp"
#include <array>

namespace barony::pad {
// ioKb packet mode reports the current USB HID keys, not individual edges.
// The modifier bits correspond to the eight SDL scancodes starting at LCTRL.
// Neither SDL events synthesized by tests nor the field editor pass through here.
struct KeyReports {
    using Keys = std::array<bool, SDL_SCANCODE_RGUI + 1>;
    Keys held{};
    bool keyboard = false;

    template<class Emit>
    void apply(const Keys& next, Emit emit) {
        for (unsigned key = 0; key < held.size(); ++key) {
            if (next[key] == held[key]) continue;
            if (next[key]) keyboard = true;
            emit(static_cast<SDL_Scancode>(key), next[key]);
        }
        held = next;
    }

    template<class Emit>
    void report(const Uint16* raw, int count, unsigned modifiers, Emit emit) {
        if (count <= 0) return; // no new packet; a released keyboard reports a zero keycode
        Keys next{};
        for (int i = 0; i < count; ++i) {
            const auto key = raw[i];
            if (key && key < SDL_SCANCODE_A) return; // rollover or hardware error
            if (key >= SDL_SCANCODE_A && key <= SDL_SCANCODE_F24) next[key] = true;
        }
        for (unsigned i = 0; i < 8; ++i) next[SDL_SCANCODE_LCTRL + i] = modifiers & (1u << i);
        apply(next, emit);
    }

    template<class Emit>
    void disconnect(Emit emit) {
        apply(Keys{}, emit);
        keyboard = false;
    }

    void pad(const State& prior, const State& current) {
        if (!keyboard) return;
        for (int i = 0; i < 15; ++i)
            if (current.buttons[i] && !prior.buttons[i]) keyboard = false;
        // Ignore stick drift, held inputs and the signed trigger rest value.
        for (int i = 0; i < 6; ++i) {
            auto direction = [i](int v) {
                if (i >= 4) return int(v > -16384);
                return int(v > 10000) - int(v < -10000);
            };
            if (direction(current.axes[i]) && direction(prior.axes[i]) != direction(current.axes[i]))
                keyboard = false;
        }
    }
};
} // namespace barony::pad
