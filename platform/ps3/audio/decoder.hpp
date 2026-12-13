#pragma once

namespace barony::audio {
// Owned and called by the decode worker. PCM is native float stereo at 48 kHz.
class Decoder {
public:
    Decoder() = default;
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    bool open(const char* path);
    void close();
    unsigned read(float* stereo, unsigned frames, bool loop);
private:
    struct State;
    State* state = nullptr;
};
}
