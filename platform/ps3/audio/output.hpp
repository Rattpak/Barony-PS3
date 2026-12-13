#pragma once

namespace barony::audio {
// Start and stop on the owner thread. The worker receives zeroed interleaved
// stereo floats at 48 kHz. Render without file I/O, allocation or blocking.
bool startOutput(void (*render)(float* stereo, unsigned frames));
void stopOutput();
unsigned outputBlocks();
unsigned underruns();
}
