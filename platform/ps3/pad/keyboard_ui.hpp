#pragma once

#include "keyboard.hpp"
#include "src/input.hpp"
#include "src/player.hpp"
#include "src/ui/Field.hpp"
#include "src/ui/Frame.hpp"
#include "src/ui/Image.hpp"
#include "src/ui/Text.hpp"

namespace barony::pad::typing {

#ifdef BARONY_PS3
inline constexpr bool enabled = true;
#else
inline bool enabled = false; // Windows scenario must opt in.
#endif
inline Field* active = nullptr;
inline Keyboard keyboard;

inline bool begin(Field& field) {
    if (active || field.getOwner() < 0 || field.getOwner() >= MAXPLAYERS ||
        !::inputs.hasController(field.getOwner())) return false;
    active = &field;
    keyboard.begin(field.getText(), field.getTextLen());
    return true;
}

inline void end(Field& field) {
    if (active == &field) active = nullptr;
}

// Poll before the root frame dispatches controls. The normal UI ticks and
// lobby updates continue. Field::deactivate also handles scene destruction.
inline void poll() {
    if (!active) return;
    Field& field = *active;
    int owner = field.getOwner();
    if (owner < 0 || owner >= MAXPLAYERS || !::inputs.hasController(owner) ||
        !field.isEditable() || field.isDisabled() || field.isInvisible() ||
        field.isToBeDeleted() || inputstr != field.getText()) {
        field.deactivate();
        return;
    }
    auto& input = ::Input::inputs[owner];
    auto pressed = [&](const char* action) {
        if (!input.consumeBinaryToggle(action)) return false;
        input.consumeBindingsSharedWithBinding(action);
        return true;
    };
    if (pressed("MenuCancel")) {
        field.deactivate();
        return;
    }
    if (pressed("MenuStart")) {
        field.setText(keyboard.draft().c_str());
        field.deactivate();
        if (auto callback = field.getCallback()) callback(field);
        return;
    }
    using Key = Keyboard::Key;
    auto held = [&](const char* action) {
        pressed(action);
        return input.binary(action);
    };
    const auto now = SDL_GetTicks();
    if (held("MenuUp") || held("AltMenuUp")) keyboard.move(Key::Up, now);
    else if (held("MenuDown") || held("AltMenuDown")) keyboard.move(Key::Down, now);
    else if (held("MenuLeft") || held("AltMenuLeft")) keyboard.move(Key::Left, now);
    else if (held("MenuRight") || held("AltMenuRight")) keyboard.move(Key::Right, now);
    else keyboard.release();
    if (pressed("MenuConfirm")) keyboard.press(Key::Type);
    if (pressed("MenuAlt1")) keyboard.press(Key::Delete);
    if (pressed("MenuAlt2")) keyboard.press(Key::Shift);
    if (pressed("MenuPageLeft")) keyboard.press(Key::Clear);
    if (pressed("MenuPageRight")) keyboard.press(Key::Space);
}

inline void draw() {
    if (!active) return;
    const SDL_Rect view{0, 0, Frame::virtualScreenX, Frame::virtualScreenY};
    auto* white = Image::get("images/system/white.png");
    if (!white || view.w <= 0 || view.h <= 0) return;
    constexpr int width = 760, height = 410;
    const int left = (view.w - width) / 2, top = (view.h - height) / 2;
    const auto text = makeColor(248, 239, 219, 255);
    const auto gold = makeColor(254, 201, 91, 255);
    const auto dark = makeColor(26, 18, 16, 255);
    auto box = [&](int x, int y, int w, int h, Uint32 color) {
        white->drawColor(nullptr, SDL_Rect{left + x, top + y, w, h}, view, color);
    };
    auto label = [&](const char* value, int x, int y, int maxWidth, Uint32 color) {
        auto* glyph = Text::get(value, "fonts/pixelmix.ttf#16#0",
            makeColor(255, 255, 255, 255), makeColor(0, 0, 0, 255));
        if (!glyph) return;
        const int w = static_cast<int>(glyph->getWidth());
        const int h = static_cast<int>(glyph->getHeight());
        const int visible = std::min(w, maxWidth);
        if (visible > 0 && h > 0) {
            glyph->drawColor(SDL_Rect{w - visible, 0, visible, h},
                SDL_Rect{left + x - visible / 2, top + y - h / 2, visible, h}, view, color);
        }
    };

    white->drawColor(nullptr, view, view, makeColor(0, 0, 0, 164));
    box(0, 0, width, height, gold);
    box(2, 2, width - 4, height - 4, dark);
    char heading[64];
    snprintf(heading, sizeof(heading), "Player %d    %s", active->getOwner() + 1,
        keyboard.full() ? "Text full" : "Enter text");
    label(heading, width / 2, 28, 690, gold);
    box(32, 50, width - 64, 42, makeColor(53, 37, 29, 255));
    label((keyboard.draft() + "_").c_str(), width / 2, 71, width - 84, text);
    for (int row = 0; row < Keyboard::rows; ++row) {
        for (int col = 0; col < Keyboard::columns; ++col) {
            const int x = 92 + 64 * col, y = 124 + 48 * row;
            const bool focus = keyboard.selected(col, row);
            if (focus) box(x - 29, y - 21, 58, 42, gold);
            const char key[] = {keyboard.letter(col, row), 0};
            label(key, x, y, 54, focus ? dark : text);
        }
    }
    label("Cross  Type     Square  Delete     Triangle  Case", width / 2, 310, 720, text);
    label("L1  Clear     R1  Space     D-pad  Move", width / 2, 344, 720, text);
    label("Start  Accept     Circle  Cancel", width / 2, 378, 720, gold);
}

} // namespace barony::pad::typing
