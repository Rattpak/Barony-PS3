#pragma once
#include <unordered_map>

namespace barony::render {
// The first camera usually handles the entire level. Keep its fade state
// next to the entity, even while a split screen or UI preview uses another.
template<class View, class Dither>
class ViewDither {
    View* first = nullptr;
    Dither local{};
    std::unordered_map<View*, Dither> others;
public:
    Dither& operator[](View* view) {
        if (!first) first = view;
        if (view && view == first) return local;
        return others[view];
    }
};
}
