#pragma once

namespace barony::audio {
// Main thread only. The returned BaronyData-relative path has static lifetime.
const char* chooseMusic();
const char* currentAudioTheme();
}
