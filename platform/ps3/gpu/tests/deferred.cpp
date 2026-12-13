#include "../capture.hpp"
#include <cstdio>
#include <cstring>
#include <string>

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL deferred line=%d\n", __LINE__); return 1; } } while (false)

int main(int argc, char **argv)
{
    using namespace barony::gpu::detail;
    CHECK(argc==4);
    static uint32_t scratch[512*1024/4];
    const std::string reference = std::string(argv[1]) + ".direct";
    DeferredFrame image;
    CHECK(!image.pending() && !image.save(argv[1]));
    int batches = 0;
    constexpr int width=1920, height=1080;
    auto read = [&](int y, int rows) {
        ++batches;
        if (y<0 || rows<1 || y+rows>height || rows>68) return false;
        for (int i=0; i<rows*width; ++i) {
            const unsigned x=i%width, line=y+i/width;
            scratch[i]=0x3c000000u|((x&255)<<16)|((line&255)<<8)|((x^line)&255);
        }
        return true;
    };
    CHECK(!image.grab(0,height,scratch,sizeof(scratch),read));
    CHECK(!image.grab(width,0,scratch,sizeof(scratch),read));
    CHECK(!image.grab(width+1,height,scratch,sizeof(scratch),read));
    CHECK(!image.grab(width,height+1,scratch,sizeof(scratch),read));
    CHECK(!image.grab(width,height,scratch,width*4-1,read));
    CHECK(!image.grab(width,height,nullptr,sizeof(scratch),read));
    unsigned char shortBuffer[2];
    CHECK(!readRgb(1,1,scratch,sizeof(scratch),read,nullptr,shortBuffer,sizeof(shortBuffer)));
    CHECK(!readRgb(1,1,scratch,sizeof(scratch),read,nullptr,nullptr,0));
    CHECK(!batches);
    CHECK(!image.grab(width,height,scratch,sizeof(scratch),[&](int y,int n) {
        return y<68 && read(y,n);
    }));
    CHECK(!image.pending() && batches==1);
    batches=0;
    CHECK(image.grab(width,height,scratch,sizeof(scratch),read));
    CHECK(image.pending() && batches==16);
    CHECK(!image.grab(width,height,scratch,sizeof(scratch),read) && batches==16);
    CHECK(!image.save(nullptr) && !image.save("") && image.pending());
#ifdef __linux__
    CHECK(!image.save("/dev/full") && image.pending());
#endif
    CHECK(writePpm(reference.c_str(),width,height,scratch,sizeof(scratch),read) && batches==32);
    std::memset(scratch,0xff,sizeof(scratch));
    CHECK(image.save(argv[1]) && !image.pending() && !image.save(argv[1]));

    FILE *expected=std::fopen(reference.c_str(),"rb"), *actual=std::fopen(argv[1],"rb");
    CHECK(expected && actual);
    constexpr char header[]="P6\n1920 1080\n255\n";
    unsigned char a[16384], b[16384];
    size_t bytes=0;
    for (;;) {
        const size_t n=std::fread(a,1,sizeof(a),expected);
        CHECK(std::fread(b,1,sizeof(b),actual)==n && !std::memcmp(a,b,n));
        if (!bytes) CHECK(n>=sizeof(header)-1 && !std::memcmp(b,header,sizeof(header)-1));
        bytes+=n;
        if (n<sizeof(a)) break;
    }
    CHECK(bytes==sizeof(header)-1+size_t(width)*height*3);
    CHECK(std::feof(expected) && std::feof(actual) && !std::ferror(expected) && !std::ferror(actual));
    CHECK(!std::fclose(expected) && !std::fclose(actual));
    CHECK(image.grab(1,1,scratch,4,[](int,int){return true;}));
    image.discard();
    CHECK(!image.pending());
    std::puts("PASS bounded 1080p deferred RGB, immediate byte identity, retry and cleanup");
}
