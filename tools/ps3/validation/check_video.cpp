// Private fixtures only. Walk all supplied clips and require decoder EOS,
// stable first images on replay, a bounded destination and a working clock.
#include "platform/ps3/video/decoder.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
using namespace barony::video;
namespace {
struct Input {
    std::FILE* file;
    long left;
    int chunk = 16384;
};
int readClip(void* opaque, char* buffer, int count) {
    auto& in = *static_cast<Input*>(opaque);
    int limit = std::min<int>(in.left, std::min(count, in.chunk));
    int n = int(std::fread(buffer, 1, limit, in.file));
    in.left -= n;
    return n;
}
uint32_t hash(const std::vector<uint8_t>& rgba) {
    uint32_t h = 2166136261u;
    for (auto b : rgba) h = (h ^ b)*16777619u;
    return h;
}
}
int main(int argc, char** argv) {
    const bool raw = argc == 3 && !std::strcmp(argv[1], "--first");
    assert(argc > 1);
    unsigned total = 0, large = 0, half = 0;
    Decoder clip;
    for (int arg = raw ? 2 : 1; arg < argc; ++arg) {
        auto f = std::fopen(argv[arg],"rb");
        assert(f && !std::fseek(f,0,SEEK_END));
        long length = std::ftell(f);
        assert(length > 0 && length <= 4194304);
        std::rewind(f);
        Input source{f,length};
        assert(clip.start(readClip,&source));
        assert(clip.height() == 256 || clip.height() == 532);
        assert(clip.width() == 352 || clip.width() == 176 || clip.width() == 734 || clip.width() == 732);
        std::vector<uint8_t> buffer(clip.width()*clip.height()*4);
        assert(!clip.copyRGBA(buffer.data(),buffer.size()));
        auto result = clip.advance();
        assert(result == Decoder::Result::frame);
        assert(!clip.copyRGBA(buffer.data(),buffer.size()-1));
        assert(clip.copyRGBA(buffer.data(),buffer.size()));
        if (raw) {
            assert(std::fwrite(buffer.data(),1,buffer.size(),stdout) == buffer.size());
            std::fclose(f);
            return 0;
        }
        auto first = hash(buffer);
        if (clip.width() == 176) ++half;
        if (clip.width() > 352) ++large;
        Pacing p{0,0xfffffff0};
        unsigned elapsed = 0;
        for (int ms=1; ms<=1001; ++ms) elapsed += p.due(0xfffffff0u + ms,clip);
        assert(elapsed == (clip.width() > 352 ? 60 : 30));
        assert(p.due(p.previous + 200,clip) == 2);
        while ((result=clip.advance()) == Decoder::Result::frame) {
            assert(clip.copyRGBA(buffer.data(),buffer.size()));
            assert(clip.frames() < 3600);
        }
        assert(result == Decoder::Result::end && clip.frames() > 1);
        total += clip.frames();
        std::rewind(f);
        source = {f,length,511};
        assert(clip.start(readClip,&source) && clip.advance() == Decoder::Result::frame);
        assert(clip.copyRGBA(buffer.data(),buffer.size()) && hash(buffer)==first);
        std::rewind(f);
        source = {f,56};
        assert(!clip.start(readClip,&source));
        if (arg==1) {
            std::rewind(f);
            source = {f,length - 1};
            assert(clip.start(readClip,&source));
            while ((result=clip.advance()) == Decoder::Result::frame) {}
            assert(result == Decoder::Result::error);
        }
        std::fclose(f);
    }
    std::printf("PASS clips=%u frames=%u narrow=%u large=%u\n",argc-1,total,half,large);
}
