#include "../pad.hpp"
#include "../controller.hpp"
#include "../capture.hpp"
#include "../keyboard.hpp"
#include "../key_reports.hpp"
#include "../prompts.hpp"
#ifdef _WIN32
#include "../../../../tools/ps3/host/glyphs.hpp"
#endif
#include <initializer_list>

using namespace barony::pad;

#define CHECK(test) do { if (!(test)) { \
    std::printf("FAIL at %d: %s (%s)\n", __LINE__, #test, SDL_GetError()); return false; \
} } while (false)

// Match the game's event handling. Device adds use indices and input and
// removal events use instance IDs. Keep a separate game-owned reference.
static SDL_GameController* added() {
    SDL_Event event{};
    SDL_GameController* result = nullptr;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_CONTROLLERDEVICEADDED && SDL_JoystickIsVirtual(event.cdevice.which)) {
            if (result) return nullptr;
            result = SDL_GameControllerOpen(event.cdevice.which);
        }
    }
    return result;
}

static bool removed(SDL_GameController* target) {
    SDL_Event event{};
    bool found = false;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_CONTROLLERDEVICEREMOVED &&
            SDL_GameControllerFromInstanceID(event.cdevice.which) == target) {
            SDL_GameControllerClose(target);
            found = true;
        }
    }
    return found;
}

static bool exerciseQueuedAdds() {
    // Simulate two consecutive PPU head insertions, including the queue
    // order used by SDL's controller watcher. Keep an unrelated event.
    SDL_Event queue[3]{};
    queue[0].type = SDL_CONTROLLERDEVICEADDED;
    queue[1].type = SDL_JOYDEVICEADDED;
    queue[2].type = SDL_CONTROLLERBUTTONDOWN;
    queue[2].cbutton.which = 39;
    CHECK(SDL_PeepEvents(queue, 3, SDL_ADDEVENT, 0, 0) == 3);
    for (int i = 0; i < 2; ++i) {
        PendingAdds pending;
        CHECK(SDL_PeepEvents(queue, 2, SDL_ADDEVENT, 0, 0) == 2);
        pending.insert(0);
    }
    SDL_Event events[7]{};
    CHECK(SDL_PeepEvents(events, 7, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) == 7);
    CHECK(events[2].type == SDL_CONTROLLERBUTTONDOWN && events[2].cbutton.which == 39);
    for (int i : {0, 3, 5}) {
        const int index = i == 0 ? 2 : i == 3 ? 1 : 0;
        CHECK(events[i].type == SDL_CONTROLLERDEVICEADDED && events[i].cdevice.which == index);
        CHECK(events[i+1].type == SDL_JOYDEVICEADDED && events[i+1].jdevice.which == index);
    }
    std::printf("PASS queued head insertions preserve order, device indices and button IDs\n");
    return true;
}

static bool exercisePhysicalInput() {
    const Layout defaults{{"MenuConfirm", "Pad0ButtonA"}, {"MenuCancel", "Pad0ButtonB"},
        {"MenuSelect", "Pad0ButtonBack"}, {"Move Forward", "Pad1StickLeftY-"}, {"Console Command", "/"}};
    const Layout custom{{"Move Forward", "[hidden]"}, {"Use", "ButtonX"}, {"Attack", "RightTrigger"},
        {"Quick Turn", "[unbound]"}, {"Voice Chat", "V"}};
    auto prompt = [&](const char* name) {
        const auto* glyph = promptButton(name, custom, defaults, "[hidden]");
        return std::string(glyph ? glyph : "");
    };
    CHECK(prompt("MenuConfirm") == "ButtonA" && prompt("MenuCancel") == "ButtonB");
    CHECK(prompt("MenuSelect") == "ButtonBack" && prompt("Move Forward") == "StickLeftY-");
    CHECK(prompt("Use") == "ButtonX" && prompt("Attack") == "RightTrigger");
    CHECK(prompt("Quick Turn").empty() && prompt("Voice Chat").empty() && prompt("Console Command").empty());
    std::puts("PASS unassigned menu prompts, per-player pad overrides and keyboard-only bindings");
    KeyReports reports;
    int down = 0, up = 0;
    auto emit = [&](SDL_Scancode key, bool pressed) {
        if (pressed) ++down;
        else ++up;
    };
    const Uint16 w[] = { SDL_SCANCODE_W }, none[] = {0}, rollover[] = {1};
    CHECK(!reports.keyboard);
    reports.report(none, 1, 0, emit);
    CHECK(!reports.keyboard && down == 0);
    reports.report(w, 1, 2, emit); // Shift + W
    CHECK(reports.keyboard && down == 2 && reports.held[SDL_SCANCODE_LSHIFT] && reports.held[SDL_SCANCODE_W]);
    reports.report(w, 1, 2, emit);
    reports.report(none, 0, 0, emit);
    reports.report(rollover, 1, 0, emit);
    CHECK(down == 2 && up == 0);
    State neutral{}, drift{}, cross{};
    drift.axes[0] = 1800;
    cross.buttons[SDL_CONTROLLER_BUTTON_A] = 1;
    reports.pad(neutral, drift);
    reports.pad(cross, cross);
    reports.pad(cross, neutral);
    CHECK(reports.keyboard);
    reports.pad(neutral, cross);
    CHECK(!reports.keyboard);
    reports.report(w, 1, 2, emit);
    reports.report(none, 1, 0, emit);
    CHECK(!reports.keyboard && up == 2 && down == 2);
    for (int axis = 0; axis < 6; ++axis) {
        reports.report(w, 1, 0, emit);
        CHECK(reports.keyboard);
        State moved{};
        moved.axes[axis] = axis >= 4 ? 0 : -20000;
        reports.pad(neutral, moved);
        CHECK(!reports.keyboard);
        reports.report(none, 1, 0, emit);
    }
    reports.report(w, 1, 2, emit);
    reports.disconnect(emit);
    CHECK(!reports.keyboard && !reports.held[SDL_SCANCODE_W] && down == up);
    std::puts("PASS physical key edges, modifiers, rollover, DS3 button/axis return and disconnect");
    return true;
}

static bool exerciseKeyboard() {
    using Key = Keyboard::Key;
    Keyboard edit;
    edit.begin("A\xc3\x89", 6);
    edit.press(Key::Delete);
    CHECK(edit.draft() == "A");
    edit.press(Key::Clear);
    edit.press(Key::Left);
    edit.press(Key::Type);
    edit.press(Key::Shift);
    edit.press(Key::Right);
    edit.press(Key::Down);
    edit.press(Key::Type);
    edit.press(Key::Space);
    edit.press(Key::Right);
    edit.press(Key::Type);
    edit.press(Key::Delete);
    edit.press(Key::Right);
    edit.press(Key::Type);
    CHECK(edit.draft() == "Pa d");
    edit.press(Key::Type);
    edit.press(Key::Type);
    CHECK(edit.full() && edit.draft() == "Pa dd");
    edit.begin("", 1);
    edit.press(Key::Space);
    CHECK(edit.full() && edit.draft().empty());
    edit.begin("", 10);
    edit.move(Key::Up, 0xffffff00u);
    edit.move(Key::Up, 0x60u);
    CHECK(edit.selected(0, 0));
    edit.move(Key::Up, 0x70u);
    CHECK(edit.selected(0, 3));
    edit.move(Key::Up, 0xdeu);
    CHECK(edit.selected(0, 2));
    edit.release();
    edit.move(Key::Up, 0xdfu);
    CHECK(edit.selected(0, 1));
    std::printf("PASS keyboard case, UTF-8 deletion, field bounds, navigation and tick wrap\n");
    return true;
}

static bool exercise() {
    Uint16 words[20] = {0, 0, 0, 0, 128, 127, 127, 128};
    CHECK(stick(0) == -32768 && stick(127) == 0 && stick(128) == 0 && stick(255) == 32767);
    CHECK(trigger(0) == -32768 && trigger(255) == 32767);
    for (int i = 1; i <= 255; ++i) {
        CHECK(stick(i) >= stick(i - 1) && trigger(i) > trigger(i - 1));
    }
    Port ports[4];
    SDL_GameController* handles[4]{};
    for (auto& port : ports) CHECK(port.attach());
    int count = 0;
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
        if (event.type != SDL_CONTROLLERDEVICEADDED || !SDL_JoystickIsVirtual(event.cdevice.which)) continue;
        CHECK(count < 4);
        handles[count] = SDL_GameControllerOpen(event.cdevice.which);
        CHECK(handles[count] && ports[count].matches(handles[count]));
        ++count;
    }
    CHECK(count == 4);
#ifdef _WIN32
    // Exercise the Windows-only glyph decision with the same SDL objects
    // held by separate controller users. Other devices must not match.
    HostScenario::TestPads named{&ports[0], &ports[1]};
    CHECK(!named.owns(nullptr) && !named.owns(handles[2]) && !named.owns(handles[3]));
    const int oldCount = SDL_GetNumAllocations();
    auto firstId = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(handles[0]));
    int deviceIndex = -1;
    for (int n = 0; n < SDL_NumJoysticks(); ++n)
        if (SDL_JoystickGetDeviceInstanceID(n) == firstId) deviceIndex = n;
    CHECK(deviceIndex >= 0);
    const auto type = SDL_GameControllerTypeForIndex(deviceIndex);
    for (int n = 1; n < 64; ++n) CHECK(SDL_GameControllerTypeForIndex(deviceIndex) == type);
    const int before = SDL_GetNumAllocations();
    for (int n = 0; n < 10000; ++n) CHECK(named.type(handles[n & 1], deviceIndex) == type);
    CHECK(SDL_GetNumAllocations() == before);
    std::printf("PASS host virtual glyphs, 64 SDL type queries retained %d allocations, 10000 device checks retained 0\n",
        before - oldCount);
#endif
    SDL_JoystickUpdate();
    for (auto* pad : handles) {
        for (int a = 0; a < 6; ++a) {
            CHECK(SDL_GameControllerGetAxis(pad, static_cast<SDL_GameControllerAxis>(a)) == 0);
        }
    }
    const int expected[16] = {4, 7, 8, 6, 11, 14, 12, 13, -1, -1, 9, 10, 3, 1, 0, 2};
    for (int bit = 0; bit < 16; ++bit) {
        words[2] = (1u << bit) & 255;
        words[3] = (1u << bit) >> 8;
        CHECK(ports[1].submit(decode(words, 8, false)));
        SDL_JoystickUpdate();
        for (int i = 0; i < 15; ++i) {
            auto button = static_cast<SDL_GameControllerButton>(i);
            CHECK(bool(SDL_GameControllerGetButton(handles[1], button)) == (expected[bit] == i));
            CHECK(!SDL_GameControllerGetButton(handles[0], button));
        }
        CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_TRIGGERLEFT) == (bit == 8 ? 32767 : 0));
        CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_TRIGGERRIGHT) == (bit == 9 ? 32767 : 0));
    }
    words[2] = words[3] = 0;
    words[4] = 255;
    words[5] = 0;
    words[6] = 0;
    words[7] = 255;
    words[18] = 64;
    words[19] = 192;
    CHECK(ports[1].submit(decode(words, 20, true)));
    SDL_JoystickUpdate();
    CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_LEFTX) == -32768);
    CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_LEFTY) == 32767);
    CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_RIGHTX) == 32767);
    CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_RIGHTY) == -32768);
    const int l = SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    const int r = SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    CHECK(l >= 8223 && l <= 8225 && r >= 24670 && r <= 24672);
    CHECK(ports[1].submit(decode(words, 7, true)));
    SDL_JoystickUpdate();
    CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_TRIGGERRIGHT) == 0);
    bool cross = false;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_CONTROLLERBUTTONDOWN && event.cbutton.button == SDL_CONTROLLER_BUTTON_A &&
            SDL_GameControllerFromInstanceID(event.cbutton.which) == handles[1]) cross = true;
    }
    CHECK(cross);
    SDL_JoystickID id = -1;
    for (int attempt = 0; attempt < 12; ++attempt) {
        ports[1].detach();
        CHECK(removed(handles[1]));
        CHECK(ports[1].attach());
        handles[1] = added();
        CHECK(handles[1]);
        CHECK(SDL_GameControllerGetAxis(handles[1], SDL_CONTROLLER_AXIS_LEFTX) == 0);
        id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(handles[1]));
        CHECK(bindingForPlayer("Pad" + std::to_string(id) + "ButtonX", 1) == "Pad1ButtonX");
        CHECK(bindingForPlayer("Pad" + std::to_string(id) + "StickRightY-", 0) == "Pad0StickRightY-");
    }
    CHECK(id >= 10);
    CHECK(bindingForPlayer("Escape", 2) == "Escape");
    CHECK(bindingForPlayer("Pad", 2) == "Pad");
    for (int i : {0, 3, 1, 2}) {
        ports[i].detach();
#ifdef _WIN32
        CHECK(!named.owns(handles[i]));
#endif
        CHECK(removed(handles[i]));
    }
    std::printf("PASS DS3 reports, 4 SDL controllers, 16 buttons, sticks, pressure, disconnect and reconnect\n");
    return true;
}

int main(int, char**) {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_EVENTS) != 0) return 2;
#ifdef BARONY_PS3
    if (!barony::pad::init()) return 3;
#else
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) return 3;
#endif
    SDL_Event initial{};
    while (SDL_PollEvent(&initial)) {}
    const bool ok = exercisePhysicalInput() && exerciseKeyboard() && exerciseQueuedAdds() && exercise();
#ifdef BARONY_PS3
    barony::pad::shutdown();
#endif
    SDL_Quit();
    return ok ? 0 : 1;
}
