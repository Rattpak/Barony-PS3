#pragma once

#include <cstdint>
#include <string>

namespace barony::pad {

// A field's value is left untouched until Start. Cancel, controller loss and
// scene changes can all discard the draft without running a field callback.
class Keyboard {
public:
    static constexpr int columns = 10;
    static constexpr int rows = 4;
    enum class Key { Up, Down, Left, Right, Type, Space, Delete, Clear, Shift };

    void begin(const char* original, std::size_t capacity) {
        value = original ? original : "";
        limit = capacity ? capacity - 1 : 0; // Field::setText reserves the terminator
        upper = true;
        x = 0;
        y = 1;
        repeating = false;
    }

    char letter(int column, int row) const {
        static constexpr char keys[] = "1234567890" "QWERTYUIOP" "ASDFGHJKL:" "ZXCVBNM-_.";
        static_assert(sizeof(keys) == columns * rows + 1);
        const char c = keys[row * columns + column];
        return !upper && c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    }

    void press(Key key) {
        switch (key) {
        case Key::Up: y = (y + rows - 1) % rows; break;
        case Key::Down: y = (y + 1) % rows; break;
        case Key::Left: x = (x + columns - 1) % columns; break;
        case Key::Right: x = (x + 1) % columns; break;
        case Key::Type:
        case Key::Space:
            if (value.size() < limit) value.push_back(key == Key::Space ? ' ' : letter(x, y));
            break;
        case Key::Shift: upper = !upper; break;
        case Key::Clear: value.clear(); break;
        case Key::Delete:
            if (!value.empty()) {
                auto offset = value.size() - 1;
                while (offset && (static_cast<unsigned char>(value[offset]) & 0xc0) == 0x80) --offset;
                value.erase(offset);
            }
            break;
        }
    }

    // Directional navigation repeats independently of the render rate.
    void move(Key direction, std::uint32_t now) {
        if (!repeating || held != direction || now - previous >= delay) {
            delay = repeating && held == direction ? 110 : 360;
            held = direction;
            previous = now;
            repeating = true;
            press(direction);
        }
    }
    void release() { repeating = false; }

    const std::string& draft() const { return value; }
    bool selected(int column, int row) const { return x == column && y == row; }
    bool full() const { return value.size() >= limit; }

private:
    std::string value;
    std::size_t limit = 0;
    int x = 0, y = 1;
    bool upper = true, repeating = false;
    Key held = Key::Up;
    std::uint32_t previous = 0, delay = 0;
};

} // namespace barony::pad
