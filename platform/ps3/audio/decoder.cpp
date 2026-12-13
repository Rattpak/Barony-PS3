#include "decoder.hpp"

#include <climits>
#include <cstdio>
#include <new>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>

namespace barony::audio {
namespace {
constexpr unsigned outputRate = 48000;
struct Frame { float left, right; };

std::size_t readFile(void* data, std::size_t size, std::size_t count, void* file) {
    return std::fread(data, size, count, static_cast<std::FILE*>(file));
}
int seekFile(void* file, ogg_int64_t offset, int whence) {
    if (offset < LONG_MIN || offset > LONG_MAX) return -1;
    return std::fseek(static_cast<std::FILE*>(file), static_cast<long>(offset), whence);
}
long tellFile(void* file) { return std::ftell(static_cast<std::FILE*>(file)); }
}

struct Decoder::State {
    OggVorbis_File stream{};
    std::FILE* file = nullptr;
    float** pcm = nullptr;
    unsigned channels = 0, rate = 0, index = 0, count = 0, phase = 0;
    Frame current{}, next{};
    bool opened = false, primed = false, finalFrame = false, ended = false;
    ~State() {
        if (opened) ov_clear(&stream);
        if (file) std::fclose(file);
    }

    bool pull(Frame& sample, bool loop) {
        if (index == count) {
            int section = 0;
            long n = ov_read_float(&stream, &pcm, 1024, &section);
            // One retry only. Empty and malformed streams must never spin.
            if (!n && loop && !std::ferror(file) && !ov_pcm_seek(&stream, 0))
                n = ov_read_float(&stream, &pcm, 1024, &section);
            if (n <= 0 || n > 1024 || !pcm) return false;
            const auto* info = ov_info(&stream, section);
            if (!info || info->channels != int(channels) || info->rate != long(rate)) return false;
            count = unsigned(n);
            index = 0;
        }
        sample = {pcm[0][index], pcm[channels - 1][index]};
        ++index;
        return true;
    }

    void lookAhead(bool loop) {
        finalFrame = !pull(next, loop);
        if (finalFrame) next = current;
    }
};

Decoder::~Decoder() { close(); }
void Decoder::close() {
    delete state;
    state = nullptr;
}

bool Decoder::open(const char* path) {
    close();
    if (!path || !*path) return false;
    state = new (std::nothrow) State;
    if (!state) return false;
    state->file = std::fopen(path, "rb");
    const ov_callbacks callbacks{readFile, seekFile, nullptr, tellFile};
    if (state->file && !ov_open_callbacks(state->file, &state->stream, nullptr, 0, callbacks)) {
        state->opened = true;
        const auto* info = ov_info(&state->stream, -1);
        if (info && (info->channels == 1 || info->channels == 2) &&
                info->rate > 0 && info->rate <= 384000) {
            state->rate = unsigned(info->rate);
            state->channels = unsigned(info->channels);
            return true;
        }
    }
    close();
    return false;
}

unsigned Decoder::read(float* stereo, unsigned frames, bool loop) {
    if (!state || !stereo || !frames || state->ended) return 0;
    auto& s = *state;
    if (!s.primed) {
        if (!s.pull(s.current, loop)) { s.ended = true; return 0; }
        s.lookAhead(loop);
        s.primed = true;
    }
    for (unsigned i = 0; i < frames; ++i) {
        // Keep the fractional source position across packets, reads and loops.
        while (s.phase >= outputRate) {
            if (s.finalFrame) { s.ended = true; return i; }
            s.phase -= outputRate;
            s.current = s.next;
            s.lookAhead(loop);
        }
        const float f = float(s.phase) * (1.f / outputRate);
        *stereo++ = s.current.left + f * (s.next.left - s.current.left);
        *stereo++ = s.current.right + f * (s.next.right - s.current.right);
        s.phase += s.rate;
    }
    return frames;
}
} // namespace barony::audio
