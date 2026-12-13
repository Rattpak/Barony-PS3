#pragma once

#include <SDL.h>
#include <cstdint>
#include <cstdio>

namespace barony::pad {

// The DS3 report supplies unsigned eight-bit axes in native u16 fields.
// Preserve the full range and leave sensitivity and dead zones to Barony.
inline Sint16 stick(Uint16 raw) {
    if (raw <= 127) return static_cast<Sint16>((int(raw) - 127) * 32768 / 127);
    if (raw > 255) return 32767;
    return static_cast<Sint16>((int(raw) - 128) * 32767 / 127);
}

inline Sint16 trigger(Uint16 pressure) {
    // SDL's full-axis trigger mapping rescales signed input to [0,32767].
    return pressure >= 255 ? 32767 : static_cast<Sint16>(int(pressure) * 257 - 32768);
}

struct State {
    Uint8 buttons[15]{};
    Sint16 axes[6]{0, 0, 0, 0, -32768, -32768};
};

inline State decode(const Uint16* words, int length, bool analog) {
    State out;
    if (!words || length < 8) return out;
    constexpr int buttons[2][8] = {
        {SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_LEFTSTICK,
         SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_START,
         SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
         SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT},
        {-1, -1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
         SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_B,
         SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_X}
    };
    for (int group = 0; group < 2; ++group) {
        for (int bit = 0; bit < 8; ++bit) {
            int index = buttons[group][bit];
            if (index >= 0) out.buttons[index] = (words[2 + group] >> bit) & 1u;
        }
    }
    out.axes[SDL_CONTROLLER_AXIS_LEFTX] = stick(words[6]);
    out.axes[SDL_CONTROLLER_AXIS_LEFTY] = stick(words[7]);
    out.axes[SDL_CONTROLLER_AXIS_RIGHTX] = stick(words[4]);
    out.axes[SDL_CONTROLLER_AXIS_RIGHTY] = stick(words[5]);
    const bool pressure = analog && length >= 20;
    out.axes[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = trigger(pressure ? words[18] : (words[3] & 1) ? 255 : 0);
    out.axes[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = trigger(pressure ? words[19] : (words[3] & 2) ? 255 : 0);
    return out;
}

// SDL 2.0.13 on PPU inserts virtual pads at the head of its list. If two
// arrive before the game polls, both add events otherwise point at index
// zero. Fix only the older add events, preserving queue order and all
// instance IDs (including button, axis and disconnect events).
struct PendingAdds {
    int joys = SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_JOYDEVICEADDED, SDL_JOYDEVICEADDED);
    int controllers = SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT,
                                     SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEADDED);
    int index = 0;

    static int SDLCALL shift(void* context, SDL_Event* event) {
        auto& pending = *static_cast<PendingAdds*>(context);
        if (event->type == SDL_JOYDEVICEADDED && pending.joys > 0) {
            --pending.joys;
            if (event->jdevice.which >= pending.index) ++event->jdevice.which;
        }
        if (event->type == SDL_CONTROLLERDEVICEADDED && pending.controllers > 0) {
            --pending.controllers;
            if (event->cdevice.which >= pending.index) ++event->cdevice.which;
        }
        return 1;
    }
    void insert(int newIndex) {
        index = newIndex;
        if (joys || controllers) SDL_FilterEvents(shift, this);
    }
};

// Retain a reference while connected, so SDL assigns real instance IDs and
// dispatches controller events through Barony's standard device handlers.
class Port {
    SDL_GameController* controller = nullptr;
    SDL_Joystick* stickHandle = nullptr;
    State last{};
public:
    Port() = default;
    Port(const Port&) = delete;
    Port& operator=(const Port&) = delete;
    bool connected() const { return controller != nullptr; }
    const State& previous() const { return last; }
    bool matches(SDL_GameController* other) const { return controller && controller == other; }

    bool attach() {
        if (connected()) return true;
        PendingAdds pendingAdds;
        if (pendingAdds.joys < 0 || pendingAdds.controllers < 0) return false;
        const int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 15, 0);
        if (index < 0) return false;
        pendingAdds.insert(index);
        const auto fail = [this, index]() {
            if (controller) SDL_GameControllerClose(controller);
            controller = nullptr;
            stickHandle = nullptr;
            SDL_JoystickDetachVirtual(index);
            return false;
        };
        // The pinned PPU SDL predates virtual joystick descriptors. Specify
        // the public SDL mapping explicitly, including both trigger axes.
        char guid[33]{}, mapping[512]{};
        SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, sizeof(guid));
        SDL_snprintf(mapping, sizeof(mapping),
            "%s,DualShock 3,a:b0,b:b1,x:b2,y:b3,back:b4,start:b6,leftstick:b7,rightstick:b8,"
            "leftshoulder:b9,rightshoulder:b10,dpup:b11,dpdown:b12,dpleft:b13,dpright:b14,"
            "leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,", guid);
        if (SDL_GameControllerAddMapping(mapping) < 0 || !SDL_IsGameController(index)) return fail();
        controller = SDL_GameControllerOpen(index);
        if (!controller) return fail();
        stickHandle = SDL_GameControllerGetJoystick(controller);
        if (!stickHandle || !submit(State{}, true)) return fail();

        // Some older SDL builds only activated the mapping after the original
        // joystick add event. Ensure one controller add event exists.
        SDL_Event pending[16];
        const auto type = SDL_CONTROLLERDEVICEADDED;
        const int count = SDL_PeepEvents(pending, 16, SDL_PEEKEVENT, type, type);
        if (count < 0) return fail();
        for (int i = 0; i < count; ++i) {
            if (pending[i].cdevice.which == index) return true;
        }
        SDL_Event added{};
        added.cdevice.type = type;
        added.cdevice.which = index;
        return SDL_PushEvent(&added) == 1 || fail();
    }

    bool submit(const State& state, bool force = false) {
        if (!stickHandle) return false;
        for (int i = 0; i < 6; ++i) {
            if (force || state.axes[i] != last.axes[i]) {
                if (SDL_JoystickSetVirtualAxis(stickHandle, i, state.axes[i]) != 0) return false;
                last.axes[i] = state.axes[i];
            }
        }
        for (int i = 0; i < 15; ++i) {
            if (force || state.buttons[i] != last.buttons[i]) {
                if (SDL_JoystickSetVirtualButton(stickHandle, i, state.buttons[i]) != 0) return false;
                last.buttons[i] = state.buttons[i];
            }
        }
        return true;
    }

    void detach() {
        if (!controller) return;
        const auto id = SDL_JoystickInstanceID(stickHandle);
        // Device indices shift as lower-numbered pads leave, IDs do not.
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            if (SDL_JoystickIsVirtual(i) && SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        }
        SDL_GameControllerClose(controller);
        controller = nullptr;
        stickHandle = nullptr;
        last = State{};
    }
};

} // namespace barony::pad
