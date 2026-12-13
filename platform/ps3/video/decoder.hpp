#pragma once
#include <cstddef>
#include <cstdint>
#include <ogg/ogg.h>
#ifdef __PPU__
// The combined PS3DEV Ogg archive supplies the older config_types.h.
typedef uint16_t ogg_uint16_t;
#endif
#include <theora/theoradec.h>

namespace barony::video {
// The supplied signs have a single Theora stream, sometimes multiplexed
// with Vorbis. Only feed the video serial number to the packet assembler.
class Decoder {
public:
    using Read = int (*)(void*, char*, int);
    enum class Result { frame, end, error };
    Decoder() = default;
    ~Decoder() { clear(); }
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    // The caller owns the seekable stream. Rewind and start again to loop.
    bool start(Read read, void* file);
    Result advance();
    bool copyRGBA(uint8_t* dest, size_t size) const;
    unsigned width() const { return info.pic_width; }
    unsigned height() const { return info.pic_height; }
    uint64_t frameDuration() const { return uint64_t(info.fps_denominator)*1000000; }
    uint32_t rate() const { return info.fps_numerator; }
    unsigned frames() const { return decoded; }
private:
    ogg_sync_state sync{};
    ogg_stream_state stream{};
    th_info info{};
    th_dec_ctx* context{};
    Read reader{};
    void* input{};
    unsigned consumed{}, decoded{};
    bool initialized{}, selected{}, ended{};
    bool packet(ogg_packet& out);
    void clear();
};

// One clock per player. Time is accumulated in fractional frame units,
// including the 60000/1001 clips. Limit the work paid on a single draw.
struct Pacing {
    uint64_t fraction{};
    uint32_t previous{};
    unsigned due(uint32_t now, const Decoder& clip) {
        const auto dt = now - previous;
        previous = now;
        const auto unit = clip.frameDuration();
        if (!unit) return 0;
        fraction += uint64_t(dt > 250 ? 50 : dt) * 1000 * clip.rate();
        auto count = fraction / unit;
        fraction %= unit;
        return count > 2 ? 2u : unsigned(count);
    }
};
}
