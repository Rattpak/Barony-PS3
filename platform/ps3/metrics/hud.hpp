#pragma once

#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(NDEBUG) && defined(__PPU__)
#include "engine.hpp"
#include "metrics.hpp"
#include "../game.hpp"
#include <cstring>

namespace barony::metrics {
// One frame per half second in a 60 Hz walk replay. Avoid reading a clock
// per widget. The three map intervals are included in the draw time.
struct HudTrace {
    using Clock = engine::Clock;
    bool sampling = false;
    unsigned frame = 0, processed = 0, hidden = 0, passive = 0, drawn = 0, fields = 0;
    unsigned process = 0, post = 0, setup = 0, scan = 0, raster = 0, markers = 0;
    engine::Stamp start{}, mapStart{};

    void begin(bool playing) {
        sampling = false;
        if (!playing) return;
        const auto next = detail::recorder.frameNumber() + 1;
        if (next % 30 || std::strcmp(platform::testName(), "walk")) return;
        *this = {};
        sampling = true;
        frame = next;
        start = Clock::now();
    }
    void split(unsigned& elapsed, engine::Stamp& previous) {
        if (!sampling) return;
        const auto now = Clock::now();
        elapsed += engine::us(previous, now);
        previous = now;
    }
    void finish() {
        if (!sampling) return;
        sampling = false;
        char line[200];
        std::snprintf(line, sizeof line,
            "BNY_HUD f=%u process=%u post=%u setup=%u draw=%u map=%u,%u,%u processed=%u hidden=%u passive=%u drawn=%u fields=%u\n",
            frame, process, post, setup, engine::us(start, Clock::now()), scan, raster, markers,
            processed, hidden, passive, drawn, fields);
        platform::log(line);
    }
};
inline HudTrace hud;
}
#define BARONY_HUD_TRACE
#endif
