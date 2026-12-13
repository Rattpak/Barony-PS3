#pragma once

#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG)
#include "render.hpp"
#include "gpu/surface_size.hpp"
#include <string_view>

namespace barony::render {

// Only LoadingScreen.cpp's 30 exact sampler keys qualify. Image keeps
// ownership of the texture. This table holds neither pixels nor pointers.
struct SpinnerCache {
    static constexpr unsigned count = 30;
    static constexpr unsigned side = 480;
    static constexpr unsigned bytes = gpu::detail::storage(side,side,false).bytes;
    static constexpr unsigned reserve = 64u*1024*1024;
    static_assert(bytes*count == 27648000);

    struct Slot {
        GLuint id = 0;
        bool drawn = false;
    } slots[count];
    unsigned live = 0, reused = 0, restored = 0;

    static unsigned index(std::string_view name) {
        constexpr std::string_view prefix = "images/ui/LoadingScreen/boulder";
        if (name.size() < prefix.size()+5 || name.size() > prefix.size()+6 ||
            name.substr(0,prefix.size()) != prefix || name.substr(name.size()-4) != ".png")
            return count;
        name.remove_prefix(prefix.size());
        name.remove_suffix(4);
        if (name.back() < '0' || name.back() > '9') return count;
        const unsigned digit = name.back()-'0';
        if (name.size()==1) return digit;
        if (name.front()!='1' && name.front()!='2') return count;
        return 10u*(name.front()-'0') + digit;
    }

    bool retain(unsigned frame, GLuint id, const gpu::Stats& memory) {
        if (frame>=count || slots[frame].id || !id || memory.localBytes>memory.localCapacity ||
            memory.localCapacity-memory.localBytes < reserve+bytes) return false;
        auto* t = findTexture(id);
        if (!t || t->device || t->w!=side || t->h!=side || !syncTexture(*t)) return false;
        // Match the ordinary Pipeline::Image draw, including the compact
        // alpha mask and any later direct updates to the resident texture.
        Bytes{}.swap(t->rgba);
        slots[frame] = {id, false};
        ++live;
        return true;
    }

    // Report reuse at powers of two only. Exclude each frame's first draw.
    bool noteDraw(GLuint id) {
        for (auto& slot : slots) if (slot.id == id && id) {
            if (!slot.drawn) { slot.drawn = true; return false; }
            ++reused;
            return reused && !(reused & (reused-1));
        }
        return false;
    }

    bool detach(GLuint id) {
        if (!live || !id) return false;
        for (auto& slot : slots) if (slot.id == id) {
            slot = {};
            --live;
            return true;
        }
        return false;
    }
};
} // namespace barony::render
#endif
