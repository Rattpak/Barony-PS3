#pragma once

namespace barony::spu {

constexpr unsigned inputBytes = 128 * 1024;
constexpr unsigned outputBytes = 64 * 1024;

// Single producer on the game thread. Failure to start leaves the PPU path
// available. Start once at boot and stop once on shutdown.
bool start();
void stop();

// Fill input() only when ready(). The worker always uses private, aligned
// buffers. Strides are multiples of 16 up to 16 KiB, parameters up to 256
// bytes copied at submission. Only the supplied parameter bytes are valid.
bool ready();
void* input();
bool submit(unsigned count, unsigned inputStride, unsigned outputStride,
            const void* params = nullptr, unsigned paramBytes = 0);

// done() polls without consuming. finish() consumes or abandons the job
// after the specified extra wait. On false, fall back to the PPU immediately.
// output() is valid only after a successful finish, until the next submit.
bool done();
// The optional tile mask occupies a separate output range. Poll once at
// lightmap setup. The main result remains in flight.
bool maskReady();
bool finish(unsigned timeoutUs = 1000);
const void* output();
unsigned jobs();

} // namespace barony::spu
