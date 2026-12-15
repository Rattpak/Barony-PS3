#include "../layout.hpp"
#include "../commands.hpp"
#include "../frame_reserve.hpp"
#include "../fifo_arena.hpp"
#include "../flip.hpp"
#include "../tone.hpp"
#include "../mesh.hpp"
#include <climits>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL line=%d\n", __LINE__); return 1; } } while (false)
int main()
{
    using namespace barony::gpu;
    using namespace barony::gpu::detail;
    for (bool triple : {false,true}) {
        Rotation r;
        r.triple=triple;
        for (unsigned n=0;n<1000;++n) {
            const auto old=r;
            r.advance();
            CHECK(r.lane!=old.lane && r.lane<2);
            CHECK(r.submitted==old.back && r.back!=r.submitted);
            CHECK(r.back<(triple ? 3u : 2u));
            CHECK(!triple || r.back!=old.submitted);
        }
    }
    for (unsigned flags=0;flags<8;++flags) {
        FlipState f;
#ifndef NDEBUG
        f.enabled=flags&4;
#endif
        CHECK(!f.stream && !f.pending);
        f.configure(flags&1,flags&2);
        const bool split=(flags&3)==3 && f.enabled;
        CHECK(f.stream==split);
        const unsigned count=49152;
        CHECK(f.first(count,0)==0 && f.first(count,1)+f.capacity(count)==count);
        CHECK(!split || f.first(count,1)==f.capacity(count));
        for (uint32_t serial : {0u,1u,UINT32_MAX-1,UINT32_MAX}) {
            const auto label=FlipState::next(serial);
            CHECK(label && label!=serial && !f.previous(serial,serial));
            f.pending=true;
            CHECK(!f.previous(0,label) && f.previous(label,label)==split);
            CHECK(!f.previous(FlipState::next(label),label));
            f.pending=false;
        }
    }
    CHECK(FlipState::next(UINT32_MAX)==1 && FlipState::next(0)==1);
    std::puts("PASS stream selection, disjoint ranges, unused textures and fence wrap");
#ifndef NDEBUG
    {
        FlipState trial;
        CHECK(trial.enabled && !trial.pending);
        int64_t stamp=1000000;
        for (unsigned delta : {0u,16683u,33367u,50050u,16683u,0u,500u}) {
            trial.submit(stamp);
            CHECK(trial.pending && trial.submitted==trial.completed+1);
            trial.complete(stamp+200,stamp+350,stamp+delta,trial.completed+1);
            CHECK(!trial.pending && trial.completed==trial.submitted);
            stamp+=delta;
        }
        CHECK(trial.completed==7 && trial.single==2 && trial.doubled==1 &&
              trial.longer==1 && trial.invalid==2 && trial.lastUs==stamp && trial.blanks==7);
        CHECK(trial.waitUs==7*150 && trial.ageUs==7*350);
        FlipState deadlines;
        for (unsigned phase : {0u,1000u,16100u,17400u}) {
            const auto now=deadlines.lastUs+phase;
            deadlines.submit(now);
            deadlines.complete(now+2000,now+2050,deadlines.lastUs+(phase<10000 ? 16683 : 33367),0);
        }
        CHECK(deadlines.behind==1 && !deadlines.unknownPhase && deadlines.queuePhaseUs==34500 &&
              deadlines.missedPhaseUs==33500 && deadlines.doubled==2);
        CHECK(trial.capacity(49152)==49152 && trial.first(49152,1)==0);
        trial.configure(true,true);
        CHECK(trial.capacity(49152)==24576 && trial.first(49152,0)==0 &&
              trial.first(49152,1)==24576);
        for (uint32_t serial : {1u,2u,UINT32_MAX}) {
            CHECK(!trial.previous(serial,serial));
            trial.submit(300);
            CHECK(trial.previous(serial,serial) && !trial.previous(FlipState::next(serial),serial) &&
                  !trial.previous(serial-1,serial));
            trial.complete(310,320,stamp+=16683,8);
        }
        std::puts("PASS flip accounting, 60 Hz cadence and invalid samples");
    }
    {
        const auto request = [](const char* data, size_t size, unsigned capacity = 6935) {
            auto* f = std::tmpfile();
            if (!f) return 0u;
            const bool written = std::fwrite(data, 1, size, f) == size && !std::fseek(f, 0, SEEK_SET);
            const auto result = written ? frameWords(f, capacity) : 0u;
            return std::fclose(f) ? 0u : result;
        };
        CHECK(frameWords(nullptr, 6935) == 512 && request("", 0) == 512);
        CHECK(request("1", 1) == 4096 && request("1\n", 2) == 4096 && request("1\r\n", 3) == 4096);
        CHECK(request("1", 1, 4096) == 512 && request("1", 1, 4097) == 4096);
        CHECK(request("0", 1) == 512 && request("1\r", 2) == 512 && request(" 1", 2) == 512);
        CHECK(request("1\0", 2) == 512 && request("1\n\n", 3) == 512 && request("1\r\nx", 4) == 512);
        std::puts("PASS frame reserve marker, bounded reads, capacity and fallback");
    }
    {
        namespace a = barony::gpu::detail::arena;
        const auto high=a::offset+3*a::bytes/4;
        const auto middle=a::offset+4*a::prefixWords;
        CHECK(a::canWrap(high,a::end-4,256));
        CHECK(!a::canWrap(high,a::end-4,a::prefixWords));
        CHECK(!a::canWrap(high+4,high,1));
        CHECK(!a::canWrap(high-4,a::end-4,256));
        CHECK(!a::canWrap(high+1,a::end-4,256));
        CHECK(!a::consumedJump(high,middle-4));
        CHECK(!a::consumedJump(a::offset,middle));
        for (unsigned get=a::offset;get<a::end;get+=4) {
            CHECK(a::consumedJump(get,middle-4)==(get<middle));
            CHECK(!a::canWrap(get,a::end-4,256) || get>=high);
        }
        constexpr uintptr_t io = 0x50100000, local = 0xc0000000;
        CHECK(a::effective(uintptr_t(0xffffffffc0000000ull))==local);
        CHECK(a::validMemory(io,io,a::mapping,local,245366784));
        CHECK(!a::validMemory(io,io,1048576,local,245366784));
        CHECK(a::offset+a::bytes+65536<=a::scratch);
        CHECK(a::scratch+524288==a::mapping);
        CHECK(a::separate(io,io+a::offset-16,16));
        CHECK(!a::separate(io,io+a::offset-12,16));
        CHECK(!a::separate(io,io+a::offset,4));
        CHECK(!a::separate(io,io+a::offset+a::bytes-4,4));
        CHECK(a::separate(io,io+a::offset+a::bytes,4));
        CHECK(!a::validMemory(io+4,io,a::mapping,local,245366784));
        CHECK(!a::validMemory(io+4,io+4,a::mapping,local,245366784));
        CHECK(!a::validMemory(io,io,524288,local,245366784));
        CHECK(!a::validMemory(io,io,a::mapping,io+0x150000,245366784));
        CHECK(!a::validMemory(io,io,a::mapping,local,UINT_MAX));
        CHECK(a::validOriginal(0x1000,0x13a0,0x13a0,0x7ffc));
        CHECK(!a::validOriginal(0x1000,0x13a0,0x13a2,0x7ffc));
        CHECK(!a::validOriginal(0x1000,0x13a0,0x7ffc,0x7ffc));
        CHECK(!a::validOriginal(0x1000,0x13a0,0x139c,0x7ffc));
        CHECK(!a::validOriginal(0x1000,0x13a0,0x13a0,0x40000));
        CHECK(a::validArena(a::offset,a::offset,a::end));
        CHECK(a::validArena(a::offset,a::end-4,a::end));
        CHECK(!a::validArena(a::offset,a::end,a::end));
        CHECK(!a::validArena(a::offset,a::offset-4,a::end));
        CHECK(!a::validArena(a::offset,a::offset+1,a::end));
        CHECK(!a::validArena(a::offset,a::offset,a::scratch));
        CHECK(a::checkOffsets([](unsigned){return true;}));
        if (a::vertices) {
            CHECK(a::vertices>=a::end+65536);
            CHECK(a::vertices+49152*40+65536<=a::scratch);
            CHECK(!a::checkOffsets([](unsigned addr){return addr!=a::vertices+4092;}));
        }
        for (const auto missing : {a::offset,0x51000u,0x5fffcu,a::end,a::scratch,a::mapping-4})
            CHECK(!a::checkOffsets([=](unsigned offset){return offset!=missing;}));
        // Exhaust every possible previous frame end. Even three complete
        // old segments plus a 512-word command will fit after the new guard.
        for (unsigned cursor=0; cursor<a::capacity; ++cursor) {
            unsigned left = a::capacity - cursor;
            if (left<=a::frame) left = a::capacity;
            CHECK(left>3*6935+512);
            CHECK(a::offset+4*(a::capacity-left+3*6935+512)<a::end);
        }
        std::puts("PASS arena mapping, guard ranges, offset rejection and frame capacity");
    }
#endif
    unsigned prev=0;
    for (unsigned channel=0; channel<=255; ++channel) {
        const unsigned index=channel*(toneEntries-1)/255;
        const unsigned output=toneEntry(index)&255;
        const double reference=255.*std::pow(1.-std::exp(-4.*channel/255.),1./.75);
        CHECK(output>=prev && std::abs(reference-output)<1.25);
        if (!channel) CHECK(!output);
        if (channel==128) CHECK(output==210);
        if (channel==255) CHECK(output==249);
        prev=output;
    }
    std::puts("PASS SDR lookup against exponential desktop scene curve, 256 levels");
    mesh::detail::Cache cache{};
    mesh::Source source{37,1,6,nullptr,nullptr};
    CHECK(!cache.resident(source) && cache.fits(source.count));
    cache.insert(source);
    CHECK(cache.resident(source) && cache.find(source).first==0);
    ++source.revision;
    CHECK(!cache.resident(source));
    cache.insert(source);
    CHECK(cache.find(source).first==6 && !cache.fits(mesh::detail::vertices-11));
    auto collision=source;
    collision.slot+=mesh::detail::Cache::size;
    CHECK(!cache.resident(collision));
    cache.insert(collision);
    CHECK(!cache.resident(source));
    cache.reset();
    CHECK(!cache.resident(collision) && cache.fits(mesh::detail::vertices));
    std::puts("PASS model cache generation, bounds, collision and reset");
    const Rect screen{0,0,1280,720};
    {
        CommandState commands;
        using C=CommandState;
        State s;
        CHECK(commands.changes(s,screen,false,false,false,false)==C::All);
        CHECK(commands.changes(s,screen,false,false,false,false)==0);
        s.texture=17;
        CHECK(commands.changes(s,screen,false,false,false,false)==(C::Shader|C::Sampler));
        CHECK(commands.changes(s,screen,false,false,false,true)==C::Sampler);
        s.texture=33;
        CHECK(commands.changes(s,screen,false,false,false,false)==(C::Sampler|C::KeepControls));
        CHECK(commands.changes(s,screen,true,false,false,false)==C::Shader);
        CHECK(commands.changes(s,screen,true,true,false,false)==C::Shader);
        CHECK(commands.changes(s,screen,true,true,true,false)==C::Shader);
        s.nearDepth=.1f; s.depthWrite=false; s.frontCW=true;
        CHECK(commands.changes(s,screen,true,true,true,false)==(C::Viewport|C::Depth|C::Cull));
        s.alphaTest=true; s.blend=true; s.repeat=true;
        CHECK(commands.changes(s,screen,true,true,true,false)==(C::Alpha|C::Blend|C::Sampler));
        s.alphaBlend=AlphaBlend::SourceOver;
        CHECK(commands.changes(s,{5,6,7,8},true,true,true,false)==(C::Blend|C::Scissor));
        commands.reset();
        CHECK(commands.changes(s,{5,6,7,8},true,true,true,false)==C::All);
        std::puts("PASS RSX state changes, program variants, sampler updates and reset");
    }
#ifndef NDEBUG
    {
        using C=CommandState;
        auto change=[&](C& c,unsigned bits,bool dirty) {
            State s;
            s.texture=bits&3;
            s.linear=bits&4;
            s.repeat=bits&8;
            return c.changes(s,screen,bits&16,bits&32,bits&64,dirty);
        };
        // Include all shader variants, null textures, dirty descriptors,
        // frame/target resets and both values of the experiment flag.
        for(unsigned a=0;a<128;++a) for(unsigned b=0;b<128;++b) {
            for(unsigned flags=0;flags<4;++flags) {
                const bool reset=flags&1, dirty=flags&2;
                C base, trial;
                samplerState.enabled=false;
                CHECK(change(base,a,false)==C::All);
                if(reset) base.reset();
                const unsigned normal=change(base,b,dirty);
                CHECK(!(normal&C::KeepControls));
                samplerState.enabled=true;
                CHECK(change(trial,a,false)==C::All);
                if(reset) trial.reset();
                const unsigned fast=change(trial,b,dirty);
                CHECK((fast&~C::KeepControls)==normal);
                const bool eligible=!flags && (a&3) && (b&3) && a!=b && (a>>2)==(b>>2);
                CHECK(bool(fast&C::KeepControls)==eligible);
                if(eligible) CHECK(normal==C::Sampler);
            }
        }
        samplerState.enabled=true;
        std::puts("PASS 65536 sampler transitions against original command masks");
    }
#endif
    State state;
    auto l = layout(state, screen, false);
    CHECK(l.clip.w == 1280 && l.clip.h == 720);
    CHECK(l.scale[0] == 640 && l.scale[1] == -360 && l.offset[2] == .5f);
    state.viewport = {640,360,640,360};
    state.scissor = {600,380,80,500};
    state.scissorEnabled = true;
    state.farDepth = .1f;
    l = layout(state, screen, false);
    CHECK(l.clip.x == 640 && l.clip.y == 380 && l.clip.w == 40 && l.clip.h == 340);
    CHECK(l.offset[0] == 960 && l.offset[1] == 540 && l.scale[2] == .05f);
    l = layout(state, screen, true);
    CHECK(l.clip.x == 600 && l.clip.w == 80);
    state.scissor = {INT_MAX-2,0,INT_MAX,20};
    CHECK(!layout(state, screen, false).clip.w);
    state.scissorEnabled = false;
    state.viewport = {-100,0,200,100};
    l = layout(state, screen, false);
    CHECK(l.clip.x == 0 && l.clip.w == 100 && l.offset[0] == 0 && l.scale[0] == 100);
    CHECK(!intersect({INT_MIN, 0, INT_MAX, 1}, screen).w);
    CHECK(!intersect({0,0,-1,1}, screen).w);
    state.viewport.h = INT_MIN;
    CHECK(!layout(state, screen, false).clip.h);
    CHECK(!validRows(4, 4, SIZE_MAX));
    CHECK(!validRows(4097, 1, 16388));
    CHECK(!validRows(4, 4, 15));
    CHECK(validRows(2, 2, 12) && validRows(4096, 4096, 16384));
    constexpr Storage tiny = storage(1, 1, true);
    CHECK(tiny.pitch == 64 && tiny.depthStart == 256 && tiny.bytes == 320);
    constexpr Storage padded = storage(127, 111, true);
    CHECK(padded.pitch == 512 && padded.depthStart == 512*111 && padded.bytes == 2*512*111);
    constexpr Storage texture = storage(4096, 4096, false);
    CHECK(!texture.depthStart && texture.bytes == 67108864);
    constexpr Storage largest = storage(4095, 4095, true);
    CHECK(largest.pitch == 16384 && largest.bytes == 134184960);
    const uint8_t bytes[] = {9, 0x12, 0x34, 0x56, 0x78};
    CHECK(pack(bytes+1) == 0x78123456);
    uint8_t result[4];
    unpack(pack(bytes+1), result);
    CHECK(!std::memcmp(bytes+1, result, 4));
    std::puts("PASS layout, clip, color, pitch and target allocation fixtures");
}
