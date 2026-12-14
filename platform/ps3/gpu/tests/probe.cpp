#include "../gpu.hpp"
#include "../commands.hpp"
#include "../mesh.hpp"
#include "../indexed.hpp"
#include "../eye.hpp"
#include "../fifo_arena.hpp"
#include "../flip.hpp"
#include "../../picking/selection.hpp"
#include "../../../../tools/ps3/picking/scene.hpp"
#include <sys/process.h>
#include <sys/systime.h>
#include <sys/tty.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(BARONY_GPU_CHECK) && !defined(NDEBUG)
#include "identity.h"
#endif

#ifndef BARONY_GPU_CHECK
SYS_PROCESS_PARAM(1001, 0x100000);
#endif

namespace {
using namespace barony::gpu;
constexpr unsigned side = 128;
uint8_t pixels[side][side][4];
constexpr Vertex tl{-1,1,0,1,0,0,1,1,1,1}, tr{1,1,0,1,1,0,1,1,1,1};
constexpr Vertex bl{-1,-1,0,1,0,1,1,1,1,1}, br{1,-1,0,1,1,1,1,1,1,1};
constexpr Vertex quad[] = {tl,bl,br,tl,br,tr};

bool pixel(int x, int y, int r, int g, int b)
{
    const auto *p = pixels[y][x];
    if (abs(p[0]-r) <= 2 && abs(p[1]-g) <= 2 && abs(p[2]-b) <= 2) return true;
    printf("gpu pixel %d,%d expected=%d,%d,%d actual=%u,%u,%u,%u\n",
           x,y,r,g,b,p[0],p[1],p[2],p[3]);
    fflush(stdout);
    return false;
}

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (false)
unsigned backendWaits(){return stats().waits - detail::queueStats.wraps;}

unsigned streamPasses() {
    if (detail::arena::active) return 4;
    return 1;
}

// This fenced GPU reference is confined to the fixture. Runtime game
// selection evaluates a single CPU sample and does not stall for readback.
int splitUidCheck() {
    namespace pick=barony::picking;
    namespace scene=pick::scene;
    static_assert(side==scene::Width);
    const auto target=createTarget(side,side);
    CHECK(target && bindTarget(target));
    CHECK(clear({},0,true,true));
    for(unsigned player=0;player<2;++player) {
        uint8_t texels[8][4];
        for(int i=0;i<8;++i) {
            texels[i][0]=texels[i][1]=texels[i][2]=255;
            texels[i][3]=(scene::rows[player][i/4] & (1u<<(i%4))) ? 255 : 0;
        }
        const auto coverage=upload(4,2,texels[0],16);
        CHECK(coverage);
        State s;
        s.viewport={0,scene::Top+int(player)*scene::Height,scene::Width,scene::Height};
        s.scissor=s.viewport;
        s.scissorEnabled=s.depthTest=s.cullBack=true;
        const bool ok=scene::draw(player,[&](scene::Plane p){
            // UID alpha is data. Only the binary mask texture discards,
            // on a dedicated sprite with a nonzero high UID byte.
            s.alphaTest=p.cutout;
            s.texture=p.cutout ? coverage : 0;
            const auto uid=pick::encode(p.uid);
            Vertex tile[6];
            for(int i=0;i<6;++i) {
                auto& v=tile[i];
                v=quad[i];
                v.x=(v.x<0 ? p.left : p.right)*2.f/scene::Width-1.f;
                v.y=1.f-(v.y>0 ? p.top : p.bottom)*2.f/scene::Height;
                v.z=p.z;
                v.r=uid.r/255.f; v.g=uid.g/255.f; v.b=uid.b/255.f; v.a=uid.a/255.f;
            }
            return draw(s,tile,6);
        });
        release(coverage);
        CHECK(ok);
    }
    const auto before=stats().waitUs;
    const uint64_t start=sysGetSystemTime();
    CHECK(readPixels({0,0,side,side},pixels[0][0],side*4));
    const uint64_t elapsed=sysGetSystemTime()-start;
    const auto wait=stats().waitUs-before;
    for(int y=0;y<int(side);++y) for(int x=0;x<int(side);++x) {
        const auto* p=pixels[y][x];
        const auto actual=pick::decode({p[0],p[1],p[2],p[3]});
        const int local=y-scene::Top;
        const auto expected=local<0 || local>=scene::Height*2 ? 0u :
            scene::expected(local/scene::Height,x,local%scene::Height);
        if(actual!=expected) {
            printf("gpu split uid x=%d y=%d expected=%08x actual=%08x\n",x,y,expected,actual);
            return __LINE__;
        }
    }
    release(target);
    CHECK(targetWidth()==width());
    printf("gpu split uid views=2 pixels=16384 readUs=%llu waitUs=%llu pass\n",
           (unsigned long long)elapsed,(unsigned long long)wait);
    return 0;
}

int commandCheck(Rect viewport) {
    State pass;
    pass.viewport=viewport;
    pass.scissorEnabled=true;
    CHECK(clear({},0xff07111b,true,true));
    const auto start=detail::queueStats;
    Vertex colors[6];
    // Reuse identical state for groups of eight, then change the scissor.
    // Check the last color in every column after at least one FIFO wrap.
    for(unsigned column=0;column<side;++column) {
        pass.scissor={viewport.x+int(column),viewport.y+16,1,4};
        for(unsigned drawIndex=0;drawIndex<8*streamPasses();++drawIndex) {
            for(int i=0;i<6;++i) {
                colors[i]=quad[i];
                colors[i].r=(column*2)/255.f;
                colors[i].g=(drawIndex%8)/7.f;
                colors[i].b=(255-column*2)/255.f;
            }
            CHECK(draw(pass,colors,6));
        }
    }
    const auto end=detail::queueStats;
    CHECK(end.wraps>start.wraps && end.kicks>start.kicks);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    for(int x=0;x<int(side);++x) {
        CHECK(pixel(x,15,7,17,27) && pixel(x,16,x*2,255,255-x*2));
        CHECK(pixel(x,19,x*2,255,255-x*2) && pixel(x,20,7,17,27));
    }
    printf("gpu repeated state kicks=%u wraps=%u waitUs=%llu\n",end.kicks-start.kicks,
           end.wraps-start.wraps,(unsigned long long)(end.waitUs-start.waitUs));
    return 0;
}

#ifndef NDEBUG
int samplerCheck(Rect viewport) {
    const uint8_t rg[]{255,0,0,255, 0,255,0,255};
    const uint8_t by[]{0,0,255,255, 255,255,0,255, 0,0,255,255, 255,255,0,255};
    const uint32_t textures[]{upload(2,1,rg,8),upload(2,2,by,8)};
    CHECK(textures[0] && textures[1] && clear({},0xff000000,true,true));
    State pass;
    pass.viewport=viewport;
    pass.scissorEnabled=true;
    const auto before=detail::samplerState;
    const auto wraps=detail::queueStats.wraps;
    // All four filter/wrap combinations. Change one setting per band and
    // the descriptor on every column. Force at least one FIFO rollover.
    for(int band=0;band<16;++band) {
        pass.linear=band&2;
        pass.repeat=(band+1)&2;
        Vertex tile[6];
        for (int i=0;i<6;++i) {
            tile[i]=quad[i];
            tile[i].u=1.375f;
            tile[i].v=.5f;
        }
        for(int x=0;x<128;++x) {
            pass.texture=textures[x&1];
            pass.scissor={viewport.x+x,viewport.y+band*8,1,8};
            CHECK(draw(pass,tile,6));
        }
    }
    const auto& trial=detail::samplerState;
    CHECK(trial.descriptors-before.descriptors==2048 && trial.kept-before.kept==2032);
    CHECK(detail::queueStats.wraps>wraps);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    for(int y=0;y<128;++y) for(int x=0;x<128;++x) {
        const int mode=(y/8)%4;
        // u=1.375 clamps to the second texel. With repeat, it samples
        // the first texel at nearest and a 75/25 mix at linear.
        const int second=mode==1 ? 0 : mode==2 ? 64 : 255;
        CHECK(pixel(x,y,x&1 ? second : 255-second,second,x&1 ? 255-second : 0));
        CHECK(pixels[y][x][3]==255);
    }
    for(auto id:textures) release(id);
    puts("BNY_SAMPLER fixture=PASS descriptors=2048 kept=2032 words=12192");
    return 0;
}
#endif

int appendCheck(Rect viewport) {
    State pass;
    pass.viewport=viewport;
    // Fill the next stream with deliberately different positions. Readback
    // fences reset the vertex cursor but leave these bytes in local memory.
    Vertex tile[6];
    for(auto& v:tile) v={0,0,0,1,0,0,1,0,1,1};
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    for(unsigned i=0;i<1024*streamPasses();++i) CHECK(draw(pass,tile,6));
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    CHECK(clear({},0xff000000,true,true));
    const auto start=detail::queueStats;
    for(int y=0;y<32;++y) for(int x=0;x<32;++x) {
        for(int i=0;i<6;++i) {
            auto& v=tile[i];
            v=quad[i];
            v.x=-1.f+(x+(v.x>0))/16.f;
            v.y=1.f-(y+(v.y<0))/16.f;
            v.r=(16+7*x)/255.f;
            v.g=(16+7*y)/255.f;
            v.b=.5f;
        }
        for (unsigned i=0;i<streamPasses();++i) CHECK(draw(pass,tile,6));
    }
    CHECK(detail::queueStats.kicks>start.kicks && detail::queueStats.wraps>start.wraps);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    for(int y=0;y<int(side);++y) for(int x=0;x<int(side);++x)
        CHECK(pixel(x,y,16+7*(x/4),16+7*(y/4),128));
    printf("gpu append tiles=1024 pixels=16384 pass\n");
    return 0;
}
unsigned packed=0;
void packQuad(const void *source,unsigned first,unsigned count,mesh::Vertex *out)
{
    const auto *in=static_cast<const Vertex *>(source);
    for (unsigned i=0;i<count;++i) {
        const auto &p=in[first+i];
        out[i]={(p.x+1)*.5f,(p.y+1)*.5f,p.z,1,1,.5f,0,1};
    }
    ++packed;
}

void packFaces(const void*,unsigned first,unsigned count,mesh::Vertex *out) {
    // Degenerate faces until the final draw, so using the first base twice fails.
    constexpr Vertex face[]={tl,br,tr,tl,bl,br};
    for(unsigned i=0;i<count;++i) {
        const auto &p=face[first+i<mesh::detail::elements ? 0 : i%6];
        out[i]={(p.x+1)*.5f,(p.y+1)*.5f,p.z,1,1,.5f,0,1};
    }
}

int meshCheck(Rect viewport) {
    State pass;
    pass.viewport=viewport;
    mesh::Source src{37,1,6,quad,packQuad};
    mesh::Transform m{};
    // Map the unit box to the left side, remap RGB to BGR, halve G.
    m.rows[0][0]=1; m.rows[0][3]=-1;
    m.rows[1][1]=2; m.rows[1][3]=-1;
    m.rows[2][2]=1; m.rows[3][3]=1;
    m.rows[4][2]=m.rows[5][1]=m.rows[6][0]=1;
    m.rows[7][0]=1; m.rows[8][1]=-1; m.rows[8][3]=1;
    m.rows[9][0]=m.rows[9][2]=m.rows[9][3]=1;
    m.rows[9][1]=.5f;
    m.rows[12][0]=32.f/255;
    CHECK(clear({},0xff07111b,true,true));
    CHECK(mesh::draw(pass,src,m,false)==mesh::Result::Drawn && packed==1);
    // Same cached geometry, new transform and post-texture addend.
    m.rows[0][3]=0;
    m.rows[12][0]=0;
    m.rows[11][0]=32.f/255;
    m.rows[10][2]=16.f/255;
    const uint8_t light[]{0,128,96,255, 0,0,0,255, 0,0,0,255, 0,255,32,255};
    pass.texture=upload(2,2,light,8);
    CHECK(pass.texture && mesh::draw(pass,src,m,true)==mesh::Result::Drawn && packed==1);
    CHECK(mesh::stats().hits==1 && mesh::stats().misses==1 && mesh::stats().used==192);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,32,64,255));
    CHECK(pixel(80,32,74,74,198));
    CHECK(pixel(112,96,74,139,109));
    // Compare the direct textured path to the standard shader on the
    // same cached mesh. Switch through a nonzero ambient draw first.
    auto direct=m;
    direct.rows[4][2]=direct.rows[6][0]=direct.rows[10][2]=0;
    direct.rows[4][0]=direct.rows[6][2]=1;
    direct.rows[11][2]=.25f;
    CHECK(mesh::draw(pass,src,direct,true)==mesh::Result::Drawn);
    static uint8_t reference[sizeof pixels];
    CHECK(readPixels(viewport,reference,side*4));
    src.unitAlpha=true;
    auto ambient=direct;
    ambient.rows[10][0]=.5f;
    CHECK(mesh::draw(pass,src,ambient,true)==mesh::Result::Drawn);
    CHECK(mesh::draw(pass,src,direct,true)==mesh::Result::Drawn && packed==1);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    CHECK(!std::memcmp(reference,pixels,sizeof pixels));
    src.unitAlpha=false;
    release(pass.texture);
    pass.texture=0;
    ++src.revision;
    CHECK(mesh::draw(pass,src,m,false)==mesh::Result::Drawn && packed==2);
    CHECK(mesh::stats().hits==4 && mesh::stats().misses==2 && mesh::stats().uploaded==384);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    CHECK(pixel(96,32,0,64,255));
    // Alternate untextured vertex programs on an unchanged cache entry.
    src.unitAlpha=true;
    auto identity=m;
    identity.rows[4][2]=identity.rows[6][0]=0;
    identity.rows[4][0]=identity.rows[6][2]=1;
    identity.rows[0][3]=-1;
    CHECK(mesh::draw(pass,src,identity,false)==mesh::Result::Drawn && packed==2);
    CHECK(mesh::draw(pass,src,m,false)==mesh::Result::Drawn && packed==2);
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,255,64,0) && pixel(96,32,0,64,255));
    if (mesh::detail::useIndices) {
        mesh::Source faces{38,1,mesh::detail::elements+6,quad,packFaces};
        CHECK(clear({},0xff07111b,true,true));
        CHECK(mesh::draw(pass,faces,m,false)==mesh::Result::Drawn);
        CHECK(mesh::stats().used==384+faces.count/6*4*sizeof(mesh::Vertex));
        m.rows[0][3]=-1;
        CHECK(mesh::draw(pass,src,m,false)==mesh::Result::Drawn);
        CHECK(readPixels(viewport,pixels[0][0],side*4));
        CHECK(pixel(16,96,0,64,255) && pixel(112,32,0,64,255) && pixel(80,96,0,64,255));
        puts("BNY_INDEX fixture=PASS");
    }
    CHECK(draw(pass,quad,6));
    CHECK(readPixels(viewport,pixels[0][0],side*4));
    CHECK(pixel(96,32,255,255,255));
    return 0;
}

bool control(State state, unsigned count)
{
    if (!clear({}, 0xff07111b, true, true) || !draw(state, quad, count) ||
        !readPixels(state.viewport, pixels[0][0], side*4)) return false;
    unsigned white = 0, bg = 0;
    for (auto &row : pixels) for (auto &p : row) {
        if (p[0] == 255 && p[1] == 255 && p[2] == 255) ++white;
        if (p[0] == 7 && p[1] == 17 && p[2] == 27) ++bg;
    }
    printf("gpu control count=%u depth=%d alpha=%d scissor=%d white=%u bg=%u rgbR=%u,%u,%u,%u\n",
           count,state.depthTest,state.alphaTest,state.scissorEnabled,white,bg,
           pixels[32][32][0], pixels[32][96][0], pixels[96][32][0], pixels[96][96][0]);
    fflush(stdout);
    return pixel(32,96,255,255,255) &&
        (count == 3 ? pixel(96,32,7,17,27) : pixel(96,32,255,255,255));
}

int run()
{
    CHECK(init());
    CHECK(width() >= 640 && height() >= 480);
    const int x = width()/2 - side/2, y = height()/2 - side/2;
    const uint8_t rgba[] = {255,0,0,255, 0,255,0,128, 7,7,7,7,
                            0,0,255,255, 255,255,0,0};
    State s;
    s.viewport = {x,y,side,side};
    s.scissor = {x+8,y-32,side,side+64};
    s.scissorEnabled = s.blend = s.alphaTest = s.depthTest = true;
    s.texture = upload(2, 2, rgba, 12);
    CHECK(s.texture && draw(s, quad, 6));
    release(s.texture);
    CHECK(stats().textureBytes != 0);
    s.texture = 0;
    s.blend = false;
    Vertex farQuad[6];
    for (unsigned i = 0; i < 6; ++i) {
        farQuad[i] = quad[i];
        farQuad[i].z = .5f;
        farQuad[i].b = 0;
    }
    CHECK(draw(s, farQuad, 6));
    CHECK(readPixels(s.viewport, pixels[0][0], side*4));
    CHECK(!stats().textureBytes && stats().triangles == 4);
    CHECK(pixel(2,32,0,0,0));
    CHECK(pixel(32,32,255,0,0));
    CHECK(pixel(96,32,0,128,0));
    CHECK(pixel(32,96,0,0,255));
    CHECK(pixel(96,96,255,255,0));
    printf("gpu before flip\n");
    const bool beforeFlip = control(s, 3);
    CHECK(present());
    // Control pass on the new back buffer with the same state and triangle.
    // A failure here is independent of the 49,152-vertex stream boundary.
    printf("gpu after flip\n");
    const bool first = control(s, 3);
    // Repeat the original textured and solid draw sequence on the new buffer.
    CHECK(clear({}, 0xff000000, true, true));
    s.texture = upload(2, 2, rgba, 12);
    s.blend = true;
    CHECK(s.texture && draw(s, quad, 6));
    release(s.texture);
    s.texture = 0;
    s.blend = false;
    CHECK(draw(s, farQuad, 6));
    CHECK(readPixels(s.viewport, pixels[0][0], side*4));
    const bool textured = pixel(32,32,255,0,0) && pixel(96,32,0,128,0) &&
                          pixel(32,96,0,0,255) && pixel(96,96,255,255,0);
    printf("gpu textured after flip=%d\n", textured);
    fflush(stdout);
    if (!first || !beforeFlip || !textured) {
        State other = s;
        control(other, 6);
        other.depthTest = false;
        control(other, 3);
        other.depthTest = true;
        other.alphaTest = false;
        control(other, 3);
        other.depthTest = other.scissorEnabled = false;
        control(other, 3);
        control(other, 6);
        control(s, 3);
    }
    CHECK(beforeFlip);
    CHECK(first);
    CHECK(textured);
    printf("gpu control triangle passed, testing stream reuse\n");
    fflush(stdout);
    // Stream one triangle beyond the 49,152-vertex allocation. The tail is
    // the only visible triangle and must survive the mid-draw fence.
    const unsigned vertices = detail::flipState.capacity(49152)+3;
    auto *batch = static_cast<Vertex *>(malloc(vertices * sizeof(Vertex)));
    CHECK(batch);
    for (unsigned i = 0; i < vertices - 3; ++i) batch[i] = tl;
    for (unsigned i = 0; i < 3; ++i) batch[vertices-3+i] = quad[i];
    const unsigned previousWaits = backendWaits();
    CHECK(clear({}, 0xff000000, true, true));
    CHECK(draw(s, batch, vertices));
    free(batch);
    CHECK(backendWaits() == previousWaits + 1);
    CHECK(readPixels(s.viewport, pixels[0][0], side*4));
    unsigned nonzero = 0;
    for (auto &row : pixels) for (auto &p : row)
        if (p[0] || p[1] || p[2]) ++nonzero;
    printf("gpu stream colored=%u draws=%u waits=%u\n", nonzero, stats().draws, stats().waits);
    fflush(stdout);
    CHECK(pixel(32,96,255,255,255));
    CHECK(pixel(96,32,0,0,0));
    CHECK(clear({}, 0xff000000, true, true));
    s.cullBack = true;
    CHECK(draw(s, quad, 6));
    CHECK(readPixels(s.viewport, pixels[0][0], side*4));
    CHECK(pixel(32,32,255,255,255));
    CHECK(clear({}, 0xff000000, true, true));
    s.frontCW = true;
    CHECK(draw(s, quad, 6));
    CHECK(readPixels(s.viewport, pixels[0][0], side*4));
    CHECK(pixel(32,32,0,0,0));
    CHECK(present() && !stats().failures);
    // Odd dimensions exercise padded rows. Clear unique top and bottom
    // colors, then draw depth-tested geometry in the middle column.
    const uint32_t target = createTarget(127, 111);
    CHECK(target && bindTarget(target));
    CHECK(targetWidth() == 127 && targetHeight() == 111);
    CHECK(stats().textureBytes == 2*512*111);
    CHECK(clear({}, 0x80203040, true, true));
    State pass;
    pass.scissorEnabled = true;
    pass.scissor = {-10,56,150,64};
    CHECK(clear(pass, 0xff506070, true, false));
    pass.scissor = {50,0,20,111};
    pass.depthTest = true;
    CHECK(draw(pass, quad, 6) && draw(pass, farQuad, 6));
    CHECK(bindTarget(0));
    CHECK(targetWidth() == width() && targetHeight() == height());
    CHECK(clear({}, 0xff000000, true, true));
    pass = {};
    pass.viewport = {x,y,side,side};
    pass.texture = target;
    CHECK(draw(pass, quad, 6));
    CHECK(readPixels(pass.viewport, pixels[0][0], side*4));
    CHECK(pixel(32,32,32,48,64) && pixels[32][32][3] == 128);
    CHECK(pixel(32,96,80,96,112) && pixel(64,96,255,255,255));
    CHECK(readTargetPixels(target, {12,10,100,100}, pixels[0][0], side*4));
    CHECK(targetWidth() == width());
    CHECK(pixel(32,32,32,48,64) && pixel(32,96,80,96,112));
    CHECK(pixel(50,96,255,255,255));
    CHECK(bindTarget(target));
    CHECK(clear({}, 0xff778899, true, false));
    CHECK(readPixels({126,110,1,1}, pixels[0][0], 4));
    CHECK(pixel(0,0,119,136,153));
    CHECK(clear({}, 0x80000000, true, false));
    Vertex translucent[6];
    for (int i = 0; i < 6; ++i) {
        translucent[i] = quad[i];
        translucent[i].a = 64.f / 255.f;
    }
    pass = {};
    pass.blend = pass.scissorEnabled = true;
    const AlphaBlend modes[] = {
        AlphaBlend::SourceAlpha, AlphaBlend::SourceOver, AlphaBlend::Additive
    };
    for (int i = 0; i < 3; ++i) {
        pass.scissor = {40*i,0,40,111};
        pass.alphaBlend = modes[i];
        CHECK(draw(pass, translucent, 6));
    }
    CHECK(readPixels({0,40,120,1}, pixels[0][0], side*4));
    const int expected[] = {112, 160, 144};
    for (int i = 0; i < 3; ++i) {
        CHECK(pixel(20+40*i,0,64,64,64));
        CHECK(abs(int(pixels[0][20+40*i][3]) - expected[i]) <= 2);
    }
#if defined(BARONY_GPU_CHECK) && !defined(NDEBUG)
    CHECK(capture(RUN_DIR "/gpu_target.ppm"));
    CHECK(targetWidth() == 127 && targetHeight() == 111);
#endif
    release(target);
    CHECK(targetWidth() == width());
    // A queued draw must finish before the same texture is changed in place.
    // The second draw must then observe the new RGB and the original right column.
    State updatePass;
    updatePass.viewport = {x,y,side,side};
    updatePass.texture = upload(2,2,rgba,12);
    CHECK(updatePass.texture && draw(updatePass,quad,6));
    const uint8_t column[] = {32,64,128,255, 9,9,9,9, 96,80,64,255};
    const unsigned beforeUpdate = backendWaits();
    CHECK(update(updatePass.texture,{0,0,1,2},column,8));
    CHECK(backendWaits() == beforeUpdate+1);
    CHECK(draw(updatePass,quad,6));
    release(updatePass.texture);
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,32,64,128) && pixel(96,32,0,255,0) && pixel(32,96,96,80,64));
    // Signed RGB offsets must be applied after texturing. A positive bias
    // on a transparent texel must leave the background untouched.
    CHECK(clear({}, 0xff07111b, true, true));
    const uint8_t shaded[] = {64,128,192,128, 255,0,0,0};
    updatePass.texture=upload(2,1,shaded,8);
    updatePass.alphaTest=true;
    Bias bias[6];
    for (int i=0;i<6;++i) {
        translucent[i]=quad[i];
        translucent[i].r=translucent[i].b=translucent[i].a=.5f;
        translucent[i].g=.25f;
        bias[i]={32.f/255,-8.f/255,16.f/255,0};
    }
    CHECK(updatePass.texture && draw(updatePass,translucent,6,bias));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,64,24,112) && abs(int(pixels[32][32][3])-64)<=2);
    CHECK(pixel(96,32,7,17,27));
    // Scene tone lookup acts on final RGB and leaves straight alpha unchanged.
    CHECK(drawScene(updatePass,translucent,6,bias));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,139,54,198) && abs(int(pixels[32][32][3])-64)<=2);
    CHECK(pixel(96,32,7,17,27));
    CHECK(drawScene(updatePass,quad,6,nullptr));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,139,210,238) && pixels[32][32][3]==128);
    State solidPass;
    solidPass.viewport=updatePass.viewport;
    CHECK(drawScene(solidPass,translucent,6,nullptr));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,210,139,210) && abs(int(pixels[32][32][3])-128)<=2);
#ifndef NDEBUG
    // Change only the normalized width. The state cache must still issue
    // the new descriptor, then restore the original for HUD depth ranges.
    detail::setEyeWidth(627);
    CHECK(drawScene(solidPass,translucent,6,nullptr));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,160,90,160) && abs(int(pixels[32][32][3])-128)<=2);
    auto overdraw=solidPass;
    overdraw.farDepth=.1f;
    CHECK(drawScene(overdraw,translucent,6,nullptr));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,210,139,210));
    {
        detail::HeldDraw held(true);
        CHECK(drawScene(overdraw,translucent,6,nullptr));
        CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
        CHECK(pixel(32,32,160,90,160) && abs(int(pixels[32][32][3])-128)<=2);
        // Non-scene UI has no LUT, even with the exact same vertex data.
        CHECK(draw(overdraw,translucent,6));
        CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
        CHECK(pixel(32,32,128,64,128) && abs(int(pixels[32][32][3])-128)<=2);
    }
    CHECK(drawScene(overdraw,translucent,6,nullptr));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,210,139,210));
    puts("BNY_EYE_HELD fixture=PASS");
    CHECK(drawScene(updatePass,quad,6,nullptr));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,90,161,203) && pixels[32][32][3]==128);
    detail::setEyeWidth(512);
    CHECK(drawScene(updatePass,translucent,6,bias));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,74,25,124) && abs(int(pixels[32][32][3])-64)<=2);
    detail::setEyeWidth(detail::toneEntries);
    CHECK(drawScene(updatePass,translucent,6,bias));
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,139,54,198));
    puts("BNY_EYE fixture=PASS widths=627,512,1024");
#endif
    CHECK(clear({}, 0xff07111b, true, true));
    CHECK(draw(updatePass,quad,6));
    release(updatePass.texture);
    CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
    CHECK(pixel(32,32,64,128,192) && pixels[32][32][3]==128 && pixel(96,32,7,17,27));
    if (const int line=meshCheck(updatePass.viewport)) return line;
    if (const int line=commandCheck(updatePass.viewport)) return line;
    if (const int line=appendCheck(updatePass.viewport)) return line;
    if (const int line=splitUidCheck()) return line;
#ifndef NDEBUG
    if (detail::samplerState.enabled) {
        if (const int line=samplerCheck(updatePass.viewport)) return line;
    }
#endif
    if (detail::flipState.enabled) {
        // An updated/released sampled texture must remain protected while
        // presentation is pending, even ahead of the next frame's first draw.
        State sample;
        sample.viewport=updatePass.viewport;
        uint8_t color[4]={51,102,153,255};
        sample.texture=upload(1,1,color,4);
        const auto& flip=detail::flipState;
        CHECK(sample.texture && draw(sample,quad,6));
        CHECK(present() && flip.pending);
        const auto before=backendWaits();
        // An unreferenced allocation, including a recycled slot, has no
        // last-use label. Updating or freeing it must not drain this flip.
        const auto allocatedBefore=stats().textureBytes;
        for (int i=0;i<2;++i) {
            const auto fresh=upload(1,1,nullptr,0);
            CHECK(fresh && update(fresh,{0,0,1,1},color,4));
            release(fresh);
            CHECK(flip.pending && stats().textureBytes==allocatedBefore && backendWaits()==before);
        }
        color[1]=23;
        CHECK(update(sample.texture,{0,0,1,1},color,4));
        CHECK(!flip.pending && backendWaits()==before+1);
        CHECK(draw(sample,quad,6));
        CHECK(readPixels(sample.viewport,pixels[0][0],side*4));
        CHECK(pixel(32,32,51,23,153));
        CHECK(draw(sample,quad,6) && present() && flip.pending);
        const auto allocated=stats().textureBytes;
        release(sample.texture);
        CHECK(flip.pending && stats().textureBytes==allocated);
        CHECK(clear({},0xff101820,true,true));
        if (flip.stream) {
            CHECK(flip.pending && stats().textureBytes==allocated);
            CHECK(readPixels(sample.viewport,pixels[0][0],side*4));
            CHECK(pixel(0,0,16,24,32));
        }
        CHECK(!flip.pending && stats().textureBytes<allocated);
        puts("BNY_FLIP fixture=PASS");
    }
    if (detail::flipState.stream) {
        State pass;
        pass.viewport=updatePass.viewport;
        const auto start=detail::queueStats.wraps;
        const auto& flip=detail::flipState;
        const auto prior=backendWaits();
        for (unsigned i=0;i<64;++i) {
            const uint8_t color[4]={uint8_t(2*i),uint8_t(255-i),91,255};
            pass.texture=upload(1,1,color,4);
            CHECK(pass.texture && clear({},0xff102030,true,true));
            for(unsigned j=0;j<64;++j) CHECK(draw(pass,quad,6));
            release(pass.texture);
            const auto queued=stats().textureBytes;
            CHECK(queued>0);
            if (i%8==7 || i%8==0) {
                CHECK(readPixels(pass.viewport,pixels[0][0],side*4));
                CHECK(pixel(32,32,color[0],color[1],color[2]));
                CHECK(!flip.pending && !stats().textureBytes);
            }
            CHECK(present() && flip.pending);
            // Only previously queued releases are retired by present().
            if (i%8>=2 && i%8<=6) CHECK(stats().textureBytes*2==queued);
        }
        CHECK(backendWaits()>prior && detail::queueStats.wraps>start);
        puts("BNY_STREAM fixture=PASS frames=64");
    } else if (detail::arena::active) {
        // With the larger frame reservation these commands must fit during
        // rendering and cause a rewind only after the flip has completed.
        State small;
        small.viewport=updatePass.viewport;
        small.scissorEnabled=true;
        small.scissor={x,y,1,1};
        CHECK(present());
        if (detail::flipState.enabled) CHECK(clear({},0xff101820,true,true));
        for (unsigned i=0; i<4; ++i) {
            const unsigned previous=detail::queueStats.wraps;
            CHECK(clear({},0xff101820,true,true));
            for (unsigned j=0; j<1024; ++j) CHECK(draw(small,quad,6));
            CHECK(readPixels(updatePass.viewport,pixels[0][0],side*4));
            CHECK(pixel(0,0,255,255,255) && pixel(1,0,16,24,32));
            CHECK(detail::queueStats.wraps==previous);
            const unsigned before=backendWaits();
            CHECK(present());
            if (detail::flipState.enabled) CHECK(clear({},0xff101820,true,true));
            CHECK(backendWaits()==before+1);
            CHECK(detail::queueStats.wraps==previous+1);
        }
        puts("BNY_ARENA fixture=PASS frames=4");
    }
    CHECK(clear({}, 0xff101820, true, true));
    State bar;
    bar.scissorEnabled = true;
    for (int row = 0; row < height(); row += 17) {
        bar.scissor = {0,row,8,17};
        CHECK(clear(bar, 0xff000000u | (unsigned(row)*0x010203u), true, false));
    }
    CHECK(overlay(48,48,4,"Barony / PS3\nLoad check",0xff50d89c));
    CHECK(readPixels({48,48,32,64}, pixels[0][0], side*4));
    CHECK(pixel(0,0,80,216,156) && pixel(16,0,16,24,32));
    CHECK(pixel(0,32,80,216,156) && pixel(8,32,16,24,32));
#ifndef NDEBUG
    CHECK(counter(48,128,4,123));
    CHECK(captureDeferred() && !captureDeferred());
#endif
    CHECK(present() && !stats().textureBytes && !stats().failures);
#ifndef NDEBUG
    CHECK(!saveDeferred(nullptr));
#ifdef BARONY_GPU_CHECK
    CHECK(saveDeferred(RUN_DIR "/gpu_display.ppm"));
    CHECK(!saveDeferred(RUN_DIR "/gpu_display.ppm"));
#endif
#endif
    return 0;
}
} // namespace

#ifdef BARONY_GPU_CHECK
int checkGpu() {
    const int result=run();
    barony::gpu::shutdown();
    return result;
}
#else
int main()
{
    const int result = run();
    char text[96];
    const int n = snprintf(text, sizeof(text), "gpu_check result=%s line=%d\n",
                           result ? "FAIL" : "PASS", result);
    u32 written;
    if (n > 0 && size_t(n) < sizeof(text)) sysTtyWrite(0, text, n, &written);
    barony::gpu::shutdown();
    return result ? 1 : 0;
}
#endif
