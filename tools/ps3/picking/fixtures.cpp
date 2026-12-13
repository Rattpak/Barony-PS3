#include "selection.hpp"
#include "scene.hpp"

#include <limits.h>
#include <initializer_list>
#include <limits>

namespace {
using namespace barony::picking;

constexpr uint32_t item = 0x89abcdef, door = 0x103, npc = 0x1ff00;
constexpr View full{1280, 720, {0, 0, 1280, 720}, 960, 540, {0, 0, 960, 540}};
constexpr View tiny{5, 5, {0, 0, 5, 5}, 5, 5, {0, 0, 5, 5}};
constexpr Draw wall{Role::Occluder};
constexpr Draw target{Role::Entity, item};

// Plane geometry is submitted in normal triangle order. For a square view,
// the center pixel falls exactly on the shared diagonal.
void quad(Sample &s, Draw d, float z, float left = -1, float right = 1)
{
    const Vertex a{left,-1,z,1,0,1}, b{right,-1,z,1,1,1};
    const Vertex c{right,1,z,1,1,0}, e{left,1,z,1,0,0};
    s.submit(d, a, b, c);
    s.submit(d, a, c, e);
}
} // namespace

// Zero means every check ran. A positive result identifies the first failing
// source line in the archived build. Keep checks active in Release.
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (false)
static int splitScenes() {
    using namespace barony::picking;
    // The display can be full-HD or 720p. Exercise native game coordinates,
    // horizontal and vertical splits and a reduced target with a top margin.
    for(int width : {1280,1920}) for(int vertical : {0,1}) {
        const int height=width*9/16;
        const int w=vertical ? width/2 : width, h=vertical ? height : height/2;
        for(unsigned player : {0u,1u}) {
            const int top=scene::Top+int(player)*scene::Height;
            const Rect camera{vertical ? int(player)*w : 0,vertical ? 0 : int(player)*h,w,h};
            const Rect render{0,top,scene::Width,scene::Height};
            const View view{width,height,camera,128,128,render};
            const Pixel other{width-camera.x-w/2,height-camera.y-h/2};
            Sample outside(view,other,Source::Pointer);
            CHECK(outside.error()==Error::OutsideViewport && !outside.uid());
            const AlphaMask coverage{scene::rows[player],2,1,1,4,2,true};
            for(int y=0;y<scene::Height;++y) for(int x=0;x<scene::Width;++x) {
                const int px=camera.x+int((x+.5)*w/scene::Width);
                const int py=camera.y+int((y+.5)*h/scene::Height);
                Sample query(view,{px,height-py},Source::BaronyCall);
                CHECK(query.location().x==x && query.location().y==top+y);
                Pixel literal;
                CHECK(locate(view,{px,height-1-py},Source::GlReadPixel,literal));
                CHECK(literal.x==x && literal.y==top+y);
                // Shift the projected geometry for the side-by-side cameras.
                const int shift=vertical ? (player ? 5 : -7) : 0;
                scene::draw(player,[&](scene::Plane p){
                    const float left=(p.left+shift)*2.f/scene::Width-1.f;
                    const float right=(p.right+shift)*2.f/scene::Width-1.f;
                    const float t=1.f-p.top*2.f/scene::Height;
                    const float b=1.f-p.bottom*2.f/scene::Height;
                    const Vertex tl{left,t,p.z,1,0,0},tr{right,t,p.z,1,1,0};
                    const Vertex bl{left,b,p.z,1,0,1},br{right,b,p.z,1,1,1};
                    const Draw d{p.uid ? Role::Entity : Role::Occluder,p.uid,
                                 p.cutout ? &coverage : nullptr};
                    query.submit(d,tl,bl,br);
                    query.submit(d,tl,br,tr);
                    return true;
                });
                CHECK(query.error()==Error::None);
                CHECK(query.uid()==scene::expected(player,x-shift,y));
            }
        }
    }
    // Odd-sized, noninteger resampling. Include the last column and row,
    // where applying a global scale before the viewport offset is incorrect.
    const View odd{1920,1080,{37,541,1877,537},1280,720,{11,361,1251,357}};
    for(int y : {0,1,268,535,536}) for(int x=0;x<1877;++x) {
        const Pixel in{37+x,541+y};
        Pixel p;
        CHECK(locate(odd,in,Source::Pointer,p));
        CHECK(p.x==11+int((x+.5)*1251/1877) && p.y==361+int((y+.5)*357/537));
        Sample q(odd,{in.x,1080-in.y},Source::BaronyCall);
        quad(q,{Role::Entity,item,nullptr,5},0);
        // Dither parity uses the absolute bottom-origin target pixel.
        CHECK(q.uid()==(((p.x^(719-p.y))&1) ? item : 0u));
    }
    return 0;
}

extern "C" int probe_picking_test()
{
    using namespace barony::picking;
    if (const int line=splitScenes()) return line;
    constexpr Rgba bytes = encode(item);
    CHECK(bytes.r == 0xef && bytes.g == 0xcd && bytes.b == 0xab && bytes.a == 0x89);
    CHECK(argb(item) == 0x89efcdabu);
    CHECK(decode(bytes) == item && decode(encode(door)) == door);
    for (unsigned shift = 0; shift < 32; shift += 8) {
        for (uint32_t byte = 0; byte < 256; ++byte) {
            const uint32_t id = byte << shift;
            CHECK(decode(encode(id)) == id);
        }
    }
    Pixel p;
    CHECK(locate(full, {0, 720}, Source::BaronyCall, p) && p.x == 0 && p.y == 0);
    CHECK(locate(full, {0, 719}, Source::GlReadPixel, p) && p.x == 0 && p.y == 0);
    CHECK(!locate(full, {0, 720}, Source::GlReadPixel, p));
    CHECK(locate(full, {1279, 719}, Source::Pointer, p) && p.x == 959 && p.y == 539);
    CHECK(!locate(full, {-1, 0}, Source::Pointer, p));
    CHECK(!locate(full, {1280, 0}, Source::Pointer, p));
    CHECK(!locate(full, {0, INT_MIN}, Source::BaronyCall, p));
    CHECK(!locate(full, {1, 0}, Source::BaronyCall, p));
    CHECK(locate(full, {640, 360}, Source::BaronyCall, p) && p.x == 480 && p.y == 270);
    CHECK(locate(full, {640, 360}, Source::GlReadPixel, p) && p.y == 269);
    const View hd{1280,720,{0,0,1280,720},1280,720,{0,0,1280,720}};
    // Exercise the UID byte range and center used in both Windows action
    // routes. The entity behavior and limb resolution live above this layer.
    for (unsigned id : {163u,303u,145u,742u,1130u,173u,285u,159u,775u,1558u}) {
        Sample s(hd, {640,360}, Source::BaronyCall);
        CHECK(s.location().x == 640 && s.location().y == 360);
        CHECK(s.mayCover({-.1f,-.1f,-.5f,-1},{.1f,.1f,.5f,1}));
        CHECK(!s.mayCover({-.1f,-.1f,-.5f,-2},{.1f,.1f,.5f,-1}));
        CHECK(!s.mayCover({.01f,-.1f,-.5f,1},{.1f,.1f,.5f,1}));
        CHECK(!s.mayCover({-.1f,-.1f,-2,1},{.1f,.1f,-1.5f,1}));
        quad(s, {Role::Entity, id}, 0);
        CHECK(s.uid() == id);
    }
    View invalid = tiny;
    invalid.render.x = INT_MAX;
    CHECK(!locate(invalid, {1, 1}, Source::Pointer, p));
    invalid = tiny;
    invalid.camera.width = 0;
    CHECK(!locate(invalid, {1, 1}, Source::Pointer, p));
    View huge{INT_MAX, INT_MAX, {0,0,INT_MAX,INT_MAX}, INT_MAX, INT_MAX, {0,0,INT_MAX,INT_MAX}};
    CHECK(locate(huge, {INT_MAX-1, INT_MAX-1}, Source::Pointer, p) && p.x == INT_MAX-1);

    for (int i = 0; i < 4; ++i) {
        const int x = (i % 2)*640, y = (i / 2)*360;
        const int u = (i % 2)*480, v = (i / 2)*270;
        View split{1280, 720, {x,y,640,360}, 960, 540, {u,v,480,270}};
        CHECK(locate(split, {x, y}, Source::Pointer, p) && p.x == u && p.y == v);
        CHECK(!locate(split, {x+640, y}, Source::Pointer, p));
        CHECK(!locate(split, {x, y+360}, Source::Pointer, p));
        CHECK(!locate(split, {x-1, y}, Source::Pointer, p));
        CHECK(!locate(split, {x, y-1}, Source::Pointer, p));
        Sample s(split, {x+320, 720-y-180}, Source::BaronyCall);
        CHECK(s.location().x == u+240 && s.location().y == v+135);
        quad(s, {Role::Entity, uint32_t(i+1)}, .1f);
        CHECK(s.error() == Error::None && s.uid() == unsigned(i+1));
    }
    const View small{2,2,{0,0,2,2},2,2,{1,1,1,1}};
    const uint8_t color[21] = {0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0x89,0xef,0xcd,0xab};
    uint32_t id;
    CHECK(readUid(color+1, 20, 12, small, {1,1}, id) && id == item);
    CHECK(!readUid(color+1, 19, 12, small, {1,1}, id) && id == 0);
    CHECK(!readUid(color+1, 20, 7, small, {1,1}, id));
    CHECK(!readUid(color+1, 20, 12, small, {0,0}, id));
    CHECK(!readUid(color+1, 20, SIZE_MAX, small, {1,1}, id));
    CHECK(!readUid(nullptr, 20, 12, small, {1,1}, id));

    Sample first(full, {640,360}, Source::Pointer);
    CHECK(first.uid() == 0);
    quad(first, {Role::Entity, door}, .35f);
    quad(first, target, -.3f);
    quad(first, {Role::Skip, npc}, -.8f);
    CHECK(first.uid() == item);
    Sample afterPickup(full, {640,360}, Source::Pointer);
    quad(afterPickup, {Role::Entity, door}, .35f);
    CHECK(afterPickup.uid() == door);
    Sample person(tiny, {2,2}, Source::Pointer);
    quad(person, {Role::Entity, npc}, .4f);
    CHECK(person.uid() == npc);
    quad(person, {Role::Occluder, 0, nullptr, 1}, -.2f);
    quad(person, target, .1f);
    CHECK(person.uid() == 0);
    Sample moved(tiny, {2,2}, Source::Pointer);
    quad(moved, wall, -.2f, -2.f, -.1f);
    quad(moved, {Role::Entity, npc}, .4f);
    CHECK(moved.uid() == npc);

    // Non-contiguous alpha bytes, padding after row one, alpha 1 is visible.
    const uint8_t alpha[] = {0,0,0,0,1, 0,0,0, 255,0,0,0,0};
    AlphaMask mask{alpha, sizeof(alpha), 8, 4, 2, 2};
    for (int y : {1,3}) {
        for (int x : {1,3}) {
            Sample s(tiny, {x,y}, Source::Pointer);
            quad(s, {Role::Entity, door}, .4f);
            quad(s, {Role::Entity, npc, &mask}, .2f);
            CHECK(s.error() == Error::None && s.uid() == (x == y ? door : npc));
        }
    }
    Sample malformed(tiny, {2,2}, Source::Pointer);
    quad(malformed, target, .5f);
    --mask.length;
    quad(malformed, {Role::Entity, door, &mask}, -.5f);
    CHECK(malformed.error() == Error::InvalidMask && malformed.uid() == 0);

    // Final packed byte is partial, with padding between the rows.
    const uint8_t bits[] = {1,1,0, 0,0};
    AlphaMask packed{bits,sizeof(bits),3,1,9,2,true};
    const View nine{9,2,{0,0,9,2},9,2,{0,0,9,2}};
    for(int y=0;y<2;++y) for(int x=0;x<9;++x) {
        Sample s(nine,{x,y},Source::Pointer);
        quad(s,{Role::Entity,npc,&packed},0);
        CHECK(s.error()==Error::None && s.uid()==(!y && (x==0 || x==8) ? npc : 0u));
    }
    --packed.length;
    Sample shortRow(nine,{8,1},Source::Pointer);
    quad(shortRow,{Role::Entity,npc,&packed},0);
    CHECK(shortRow.error()==Error::InvalidMask && !shortRow.uid());

    const Vertex a{-1,-1,0,1}, b{1,-1,0,1}, c{0,1,0,1};
    Sample tri(tiny, {2,2}, Source::Pointer);
    tri.submit(target, c, b, a);
    tri.submit(target, a, a, b);
    quad(tri, target, 1.1f);
    quad(tri, target, 1.f); // clear value equals far depth and the test is LESS
    quad(tri, target, -1.1f);
    CHECK(tri.uid() == 0);
    tri.submit(target, a, b, {0,1,-1.5f,1});
    CHECK(tri.uid() == item);
    quad(tri, {Role::Entity, npc}, -.75f);
    CHECK(tri.uid() == item); // tie keeps the original fragment
    quad(tri, {Role::Entity, door}, .5f, -1, 1);
    CHECK(tri.uid() == item);
    quad(tri, {Role::Entity, door, nullptr, 10, .1f}, .5f);
    CHECK(tri.uid() == door);
    Sample eye(tiny, {2,2}, Source::Pointer);
    eye.submit(target, a, b, {0,1,0,-2});
    CHECK(eye.uid() == 0);
    eye.submit(target, a, b, {0,1,0,-.5f});
    CHECK(eye.uid() == item);
    Sample uv(tiny, {2,2}, Source::Pointer);
    const uint8_t stripes[] = {255, 0};
    const AlphaMask stripesMask{stripes, 2, 2, 1, 2, 1};
    // Projected top is halfway up the triangle, but has only 1/5 of the
    // weight for UV interpolation because w=4. Affine interpolation misses.
    uv.submit({Role::Entity, npc, &stripesMask}, a, b, {0,4,0,4,1,0});
    CHECK(uv.uid() == npc);
    Sample pair(tiny, {2,2}, Source::Pointer);
    pair.submit(target, a, b, {1,1,0,1});
    pair.submit({Role::Entity, npc}, a, {1,1,0,1}, {-1,1,0,1});
    CHECK(pair.uid() == item);
    Sample noDepth(tiny, {2,2}, Source::Pointer);
    quad(noDepth, {Role::Entity, npc, nullptr, 10, 1, false}, -.5f);
    quad(noDepth, target, 0);
    CHECK(noDepth.uid() == item);
    Sample invalidVertex(tiny, {2,2}, Source::Pointer);
    invalidVertex.submit(target, a, b, {std::numeric_limits<float>::infinity(),1,0,1});
    CHECK(invalidVertex.error() == Error::InvalidVertex);

    const View grid{16,16,{0,0,16,16},16,16,{0,0,16,16}};
    const unsigned expected[] = {0,1,4,16,64,128,192,240,252,255,256};
    for (unsigned value = 0; value <= 10; ++value) {
        unsigned covered = 0;
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                Sample s(grid, {x,y}, Source::Pointer);
                quad(s, {Role::Entity, npc, nullptr, value}, 0);
                covered += s.uid() == npc;
                if (value == 1) CHECK((s.uid() == npc) == (x == 0 && y == 15));
            }
        }
        CHECK(covered == expected[value]);
    }
    return 0;
}

#ifdef BARONY_PICKING_TEST_MAIN
#include <stdio.h>
int main()
{
    const int fail = probe_picking_test();
    if (fail) printf("FAIL picking fixture line %d\n", fail);
    else puts("PASS picking fixtures");
    return fail ? 1 : 0;
}
#endif
