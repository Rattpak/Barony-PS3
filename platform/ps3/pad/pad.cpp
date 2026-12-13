#include "pad.hpp"
#include "controller.hpp"
#include "key_reports.hpp"
#include "physical.hpp"
#include <io/pad.h>
#include <io/kb.h>

// The pinned SDL2 exports its keyboard core separately. Normally SDL video
// starts this core; we use the RSX display directly and have no SDL window.
extern "C" int SDL_KeyboardInit();
extern "C" void SDL_KeyboardQuit();
extern "C" int SDL_SendKeyboardKey(Uint8 state, SDL_Scancode code);

// The linked SDL2 archive also contains a legacy PSL1GHT joystick driver.
// It would enumerate the same pads and consume ioPadGetData reports a
// second time. Route only its old inventory call here, via --wrap.
// The bridge uses ioPadGetInfo2, including pressure capabilities.
extern "C" s32 __wrap_ioPadGetInfo(padInfo* info) {
    if (!info) return PAD_ERROR_INVALID_PARAMETER;
    *info = padInfo{};
    return PAD_OK;
}

namespace barony::pad {
namespace {
static_assert(PAD_BUTTON_OFFSET_DIGITAL1 == 2 && PAD_BUTTON_OFFSET_DIGITAL2 == 3);
static_assert(PAD_BUTTON_OFFSET_ANALOG_RIGHT_X == 4 && PAD_BUTTON_OFFSET_ANALOG_LEFT_Y == 7);
static_assert(PAD_BUTTON_OFFSET_PRESS_L2 == 18 && PAD_BUTTON_OFFSET_PRESS_R2 == 19);
static_assert(PAD_CTRL_CROSS == 64 && PAD_CTRL_START == 8 && PAD_CTRL_SELECT == 1);

struct Device {
    Port port;
    bool pressure = false;
    bool loggedFailure = false;
#ifdef BARONY_PS3_DEBUG_PROFILE
    unsigned generation = 0;
#endif
};

Device devices[MAX_PORT_NUM];
bool active = false;
bool ownsPad = false;
bool ownsKeys = false;
bool ownsSDLKeys = false;
KeyReports keys;
int keyboardPort = -1;
Uint32 nextProbe = 0;

void emitKey(SDL_Scancode code, bool down) {
    SDL_SendKeyboardKey(down ? SDL_PRESSED : SDL_RELEASED, code);
}

void releaseKeyboard() {
    keys.disconnect(emitKey);
    keyboardPort = -1;
}

void pollKeyboard(bool intercepted) {
    static_assert(KB_RAWKEY_A == SDL_SCANCODE_A && KB_RAWKEY_UP_ARROW == SDL_SCANCODE_UP);
    if (!ownsKeys) return;
    const auto now = SDL_GetTicks();
    if (keyboardPort < 0 && !SDL_TICKS_PASSED(now, nextProbe)) return;
    KbInfo info{};
    if (intercepted || ioKbGetInfo(&info) != 0 || (info.info & 1) ||
        (keyboardPort >= 0 && !info.status[keyboardPort])) {
        releaseKeyboard();
        nextProbe = now + 250;
        return;
    }
    if (keyboardPort < 0) {
        nextProbe = now + 250;
        // Barony has a single local keyboard seat, independent of pad assignments.
        for (int port = 0; port < MAX_KB_PORT_NUM; ++port) {
            if (info.status[port] && !ioKbSetReadMode(port, KB_RMODE_PACKET) &&
                !ioKbSetCodeType(port, KB_CODETYPE_RAW)) {
                keyboardPort = port;
                break;
            }
        }
        if (keyboardPort < 0) return;
    }
    KbData data{};
    if (ioKbRead(keyboardPort, &data) != 0 || data.nb_keycode < 0 || data.nb_keycode > MAX_KEYCODES) {
        releaseKeyboard();
        nextProbe = now + 250;
        return;
    }
    keys.report(data.keycode, data.nb_keycode, data.mkey._KbMkeyU.mkeys, emitKey);
}
}

bool keyboardActive() { return keys.keyboard; }

#ifdef BARONY_PS3_DEBUG_PROFILE
Attachment attachedTo(SDL_GameController* controller) {
    for(unsigned i=0;i<MAX_PORT_NUM;++i) {
        if(devices[i].port.matches(controller)) return {i+1,devices[i].generation};
    }
    return {};
}
unsigned presentPorts() {
    unsigned mask=0;
    for(unsigned i=0;i<MAX_PORT_NUM;++i)
        if(devices[i].port.connected()) mask |= 1u << i;
    return mask;
}
#endif

bool init() {
    if (active) return true;
    padInfo2 info{};
    const bool alreadyReady = ioPadGetInfo2(&info) == PAD_OK;
    // There is no SDL video window on this platform. XMB interception is
    // checked explicitly in pump().
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) return false;
    active = true;
    // The pinned SDL2 initialises libio itself. Other builds may omit it.
    if (ioPadGetInfo2(&info) != PAD_OK && ioPadInit(MAX_PORT_NUM) != PAD_OK) {
        shutdown();
        return false;
    }
    ownsPad = !alreadyReady;
    ownsSDLKeys = SDL_GetKeyFromScancode(SDL_SCANCODE_A) == SDLK_UNKNOWN && SDL_KeyboardInit() == 0;
    ownsKeys = SDL_GetKeyFromScancode(SDL_SCANCODE_A) == SDLK_a && ioKbInit(MAX_KB_PORT_NUM) == 0;
    nextProbe = SDL_GetTicks();
    return true;
}

void pump() {
    if (!active) return;
    padInfo2 info{};
    const bool ready = ioPadGetInfo2(&info) == PAD_OK;
    pollKeyboard(ready && (info.info & 1));
    // The pinned SDL decrements all queued add indices on removal. Handle
    // unplugged pads before queuing any new arrivals in this sample.
    const auto present = [&info](unsigned i) {
        return (info.port_status[i] & 1) && info.device_type[i] == PAD_TYPE_STANDARD;
    };
    for (unsigned i = 0; ready && i < MAX_PORT_NUM; ++i) {
        if (present(i)) continue;
        auto& device = devices[i];
        if (device.port.connected()) {
            device.port.detach();
            std::printf("[Pad] disconnected port %u\n", i + 1);
        }
        device.loggedFailure = false;
    }
    for (unsigned i = 0; i < MAX_PORT_NUM; ++i) {
        auto& device = devices[i];
        auto& port = device.port;
        if (ready && !present(i)) continue;
        if (!ready || (info.info & 1)) {
            if (port.connected()) port.submit(State{});
            continue;
        }
        if (!port.connected()) {
            if (!port.attach()) {
                if (!device.loggedFailure) {
                    std::printf("[Pad] cannot open port %u: %s\n", i + 1, SDL_GetError());
                    device.loggedFailure = true;
                }
                continue;
            }
#ifdef BARONY_PS3_DEBUG_PROFILE
            ++device.generation;
#endif
            device.pressure = (info.device_capability[i] & 2) &&
                ioPadSetPressMode(i, PAD_PRESS_MODE_ON) == PAD_OK;
            std::printf("[Pad] connected port %u, pressure %d\n", i + 1, device.pressure);
        }
        padData data{};
        const auto rc = ioPadGetData(i, &data);
        // Zero length means no change, including during held actions.
        if (rc == PAD_OK && data.len == 0) continue;
        const State state = rc == PAD_OK ? decode(data.button, data.len, device.pressure) : State{};
        keys.pad(port.previous(), state);
        if (!port.submit(state)) {
            std::printf("[Pad] update failed for port %u: %s\n", i + 1, SDL_GetError());
            port.detach();
        }
    }
    SDL_JoystickUpdate();
}

void shutdown() {
    if (!active) return;
    releaseKeyboard();
    if (ownsKeys) ioKbEnd();
    if (ownsSDLKeys) SDL_KeyboardQuit();
    ownsKeys = ownsSDLKeys = false;
    for (auto& device : devices) device.port.detach();
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    if (ownsPad) ioPadEnd();
    active = ownsPad = false;
}
} // namespace barony::pad
