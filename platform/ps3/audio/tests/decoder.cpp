#include "../decoder.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>

int main(int argc, char** argv) {
    assert(argc == 3);
    barony::audio::Decoder decoder;
    float block[2 * 509];
    assert(!decoder.open(nullptr) && !decoder.open("") && !decoder.read(block, 1, false));
    for (int i = 1; i < 3; ++i) {
        OggVorbis_File reference{};
        auto* fp = std::fopen(argv[i], "rb");
        assert(fp && ov_open(fp, &reference, nullptr, 0) == 0);
        const auto* info = ov_info(&reference, -1);
        assert(info && info->channels == i);
        const auto rate = info->rate;
        const auto source = ov_pcm_total(&reference, -1);
        const auto expected = (source * 48000 + rate - 1) / rate;
        ov_clear(&reference);
        assert(expected > 509 && decoder.open(argv[i]));
        float prefix[2 * 509];
        assert(decoder.read(prefix, 509, false) == 509);
        assert(decoder.open(argv[i]));
        long long frames = 0;
        bool audible = false, separate = false;
        for (;;) {
            const unsigned size = frames ? 509 : 37;
            const auto n = decoder.read(block, size, false);
            assert(n <= size);
            for (unsigned k = 0; k < n; ++k) {
                const float l = block[2 * k], r = block[2 * k + 1];
                assert(std::isfinite(l) && std::isfinite(r));
                if (frames + k < 509) {
                    assert(l == prefix[2 * (frames + k)] && r == prefix[2 * (frames + k) + 1]);
                }
                audible |= std::fabs(l) > 0.001f;
                separate |= l != r;
            }
            frames += n;
            assert(frames <= expected);
            if (n < size) break;
        }
        assert(frames == expected && audible && separate == (i == 2));
        assert(!decoder.read(block, 1, false));
        if (i == 1) {
            assert(decoder.open(argv[i]));
            for (long long pos = 0; pos < expected * 2; pos += 509)
                assert(decoder.read(block, 509, true) == 509);
        }
        decoder.close();
        decoder.close();
        std::printf("PASS %d channels %ld Hz -> 48000 Hz %lld frames\n", i, rate, frames);
    }
}
