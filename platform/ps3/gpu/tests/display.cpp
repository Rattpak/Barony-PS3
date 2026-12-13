#include "../capture.hpp"
#include "../overlay.hpp"
#include <climits>
#include <cstdio>
#include <cstring>

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL line=%d\n", __LINE__); return 1; } } while (false)
int main(int argc, char **argv)
{
    using namespace barony::gpu;
    using namespace barony::gpu::detail;
    CHECK(argc == 4);
    bool painted[16][16]{};
    const auto paint = [&](Rect rect) {
        if (rect.x < 0 || rect.y < 0 || rect.x + rect.w > 16 || rect.y + rect.h > 16 ||
            !rect.w || !rect.h) return false;
        for (int y = rect.y; y < rect.y + rect.h; ++y)
            for (int x = rect.x; x < rect.x + rect.w; ++x) painted[y][x] = true;
        return true;
    };
    CHECK(textRuns(16,16,0,0,1,"B\r\nl",paint));
    CHECK(painted[0][0] && !painted[0][4] && painted[1][4] && !painted[7][0]);
    CHECK(painted[8][0] && !painted[8][2] && painted[14][4]);
    CHECK(textRuns(16,16,-3,-3,2,"AAA\nA",paint));
    CHECK(textRuns(16,16,INT_MAX,INT_MIN,4096,"\t?!",paint));
    CHECK(!textRuns(16,16,0,0,0,"a",paint));
    CHECK(!textRuns(16,16,0,0,1,nullptr,paint));
    CHECK(!textRuns(16,16,0,0,1,"x",[](Rect){return false;}));
    for (unsigned i = 0; i <= 255; ++i)
        for (unsigned row = 0; row < 7; ++row) CHECK(glyph(i)[row] < 32);

    uint32_t scratch[6]{};
    int batches = 0;
    auto read = [&](int y, int count) {
        ++batches;
        for (int i = 0; i < 3*count; ++i)
            scratch[i] = 0xee000000u | ((y + i/3) << 16) | (i%3 << 8) | 187;
        return true;
    };
    CHECK(!writePpm(argv[1],3,5,scratch,11,read));
    CHECK(!writePpm(argv[1],3,5,scratch,24,[](int,int){return false;}));
    CHECK(writePpm(argv[1],3,5,scratch,sizeof(scratch),read) && batches == 3);
    FILE *in = fopen(argv[1], "rb");
    CHECK(in);
    char header[12]{};
    CHECK(fread(header,1,11,in) == 11 && !std::strcmp(header,"P6\n3 5\n255\n"));
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 3; ++x)
            CHECK(fgetc(in) == y && fgetc(in) == x && fgetc(in) == 187);
    CHECK(fgetc(in) == EOF && feof(in) && !fclose(in));
    static uint32_t block[640*23];
    CHECK(writePpm(argv[2],127,111,block,sizeof(block),[](int, int count) {
        for (int i = 0; i < count*127; ++i) block[i] = i%127 < 120 ? 0x404040 : 0;
        return true;
    }));
    static uint32_t frame[480][640];
    for (int y = 0; y < 480; ++y)
        for (int x = 0; x < 640; ++x)
            frame[y][x] = x < 8 ? (y/17*17)*0x010203u : 0xff101820u;
    uint32_t color = 0xff50d89c;
    const auto text = [&](Rect r) {
        for (int y = r.y; y < r.y+r.h; ++y)
            for (int x = r.x; x < r.x+r.w; ++x) frame[y][x] = color;
        return true;
    };
    CHECK(textRuns(640,480,48,48,4,"Barony / PS3\nLoad check",text));
    color = 0xffffffff;
    CHECK(textRuns(640,480,48,128,4,"FRAME 000123",text));
    CHECK(writePpm(argv[3],640,480,block,sizeof(block),[](int y, int count) {
        std::memcpy(block,frame[y],count*sizeof(frame[0]));
        return true;
    }));
    std::puts("PASS overlay clipping, glyphs, batched RGB and final partial batch");
}
