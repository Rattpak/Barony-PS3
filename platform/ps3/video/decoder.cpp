#include "decoder.hpp"
#include <cstring>

namespace barony::video {
void Decoder::clear() {
    if (context) th_decode_free(context);
    if (selected) ogg_stream_clear(&stream);
    if (initialized) {
        ogg_sync_clear(&sync);
        th_info_clear(&info);
    }
    context = nullptr;
    selected = initialized = ended = false;
    consumed = decoded = 0;
}

bool Decoder::packet(ogg_packet& out) {
    for (;;) {
        if (selected) {
            int r = ogg_stream_packetout(&stream, &out);
            if (r) return r == 1;
            if (ogg_stream_eos(&stream)) return false; // missing final packet
        }
        ogg_page page{};
        int r = ogg_sync_pageout(&sync, &page);
        if (r < 0) return false; // CRC mismatch or missing capture pattern
        if (!r) {
            constexpr int chunk = 16384;
            if (consumed >= 4u*1024*1024) return false;
            char* data = ogg_sync_buffer(&sync, chunk);
            if (!data) return false;
            int n = reader(input, data, chunk);
            if (n <= 0 || n > chunk || ogg_sync_wrote(&sync, n)) return false;
            consumed += unsigned(n);
            continue;
        }
        if (!selected) {
            if (!ogg_page_bos(&page)) return false;
            if (page.body_len < 7 || std::memcmp(page.body, "\x80theora", 7)) continue;
            if (ogg_stream_init(&stream, ogg_page_serialno(&page))) return false;
            selected = true;
        }
        if (ogg_page_serialno(&page) != stream.serialno) continue;
        // Reject a long unterminated packet before growing the Ogg buffer.
        if (stream.body_fill - stream.body_returned > 512*1024 ||
            ogg_stream_pagein(&stream, &page)) return false;
    }
}

bool Decoder::start(Read read, void* file) {
    clear();
    if (!read || !file || ogg_sync_init(&sync)) return false;
    th_info_init(&info);
    initialized = true;
    input = file;
    reader = read;
    th_comment comment;
    th_comment_init(&comment);
    th_setup_info* setup = nullptr;
    bool ok = true;
    for (int i = 0; i < 3 && ok; ++i) {
        ogg_packet header{};
        ok = packet(header) && header.bytes > 0 && header.bytes <= 65536 &&
            th_decode_headerin(&info, &comment, &setup, &header) > 0;
    }
    // Validate before libtheora allocates its frame buffers.
    if (ok && setup && info.pixel_fmt == TH_PF_420 &&
        info.frame_width <= 736 && info.frame_height <= 544 &&
        info.pic_width && info.pic_width <= info.frame_width &&
        info.pic_height && info.pic_height <= info.frame_height &&
        info.pic_x <= info.frame_width - info.pic_width &&
        info.pic_y <= info.frame_height - info.pic_height &&
        info.fps_numerator && info.fps_denominator &&
        info.fps_numerator <= 60ULL * info.fps_denominator)
        context = th_decode_alloc(&info, setup);
    if (setup) th_setup_free(setup);
    th_comment_clear(&comment);
    return context != nullptr;
}

Decoder::Result Decoder::advance() {
    if (!context) return Result::error;
    if (ended) return Result::end;
    ogg_packet encoded{};
    if (!packet(encoded)) return Result::error;
    const int r = th_decode_packetin(context, &encoded, nullptr);
    if (r && (r != TH_DUPFRAME || !decoded)) return Result::error;
    ended = encoded.e_o_s != 0;
    ++decoded;
    return Result::frame;
}

static uint8_t channel(int value) {
    const int v = (value + 128) >> 8;
    return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v);
}

bool Decoder::copyRGBA(uint8_t* dest, size_t size) const {
    th_ycbcr_buffer planes;
    if (!context || !decoded || !dest || size < size_t(width())*height()*4 ||
        th_decode_ycbcr_out(context, planes)) return false;
    // Theora 4:2:0, limited-range BT.601. Emit bytes in RSX upload order.
    for (unsigned y = info.pic_y; y < info.pic_y + height(); ++y) {
        auto plane = [&](int i) {
            return planes[i].data + ptrdiff_t(y >> (i != 0))*planes[i].stride;
        };
        const auto* luma = plane(0);
        const auto* cb = plane(1);
        const auto* cr = plane(2);
        for (unsigned x = info.pic_x; x < info.pic_x + width(); ++x) {
            const int c = 298 * (int(luma[x])-16);
            const int u = int(cb[x/2])-128;
            const int v = int(cr[x/2])-128;
            *dest++ = channel(c + 409*v);
            *dest++ = channel(c - 100*u - 208*v);
            *dest++ = channel(c + 516*u);
            *dest++ = 255;
        }
    }
    return true;
}
}
