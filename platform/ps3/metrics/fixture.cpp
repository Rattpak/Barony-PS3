#include "metrics.hpp"

#ifdef __PPU__
#include <sys/process.h>
#include <sys/tty.h>
#include <string.h>
SYS_PROCESS_PARAM(1001, 0x100000);
static void emit(const char *s)
{
    u32 written=0;
    sysTtyWrite(0,s,strlen(s),&written);
}
int main()
{
    using namespace barony;
    if (!gpu::init()) return 1;
    const bool active=metrics::start("fixture","link","metrics",1,0,emit);
    if (active && gpu::present()) metrics::frame(metrics::Phase::Loading,0);
    metrics::finish();
    gpu::shutdown();
}
#else
#include "engine.hpp"
#include "entities.hpp"
#include "../ui/lookup.hpp"
#include <cstdlib>
#include <cstdio>
#include <string>
using namespace barony::metrics;
#define CHECK(x) do { if (!(x)) std::abort(); } while (false)
static void emit(const char *s)
{
    CHECK(strlen(s)<512 && s[strlen(s)-1]=='\n');
    std::fputs(s,stdout);
}
static void lookupTest()
{
    using namespace barony::ui;
    struct Widget {
        std::string name;
        const char* getName() const { return name.c_str(); }
    };
    Lookup<Widget> cache;
    // Force two exact-hash collisions. A common prefix, different flag,
    // different case or color must never resolve to the first resource.
    std::string path="*#images/ui/inventory/background.png";
    Widget image{path}, variant{"#images/ui/inventory/background.png"};
    const auto hash=keyHash(path);
    cache.emplace(hash,&image);
    cache.emplace(hash,&variant);
    path[0]='!';
    cache.rehash(128);
    CHECK(findCached(cache,hash,image.getName())==&image);
    CHECK(findCached(cache,hash,variant.getName())==&variant);
    CHECK(!findCached(cache,hash,path.c_str()));
    CHECK(!findCached(cache,hash,"*#images/ui/Inventory/background.png"));
    CHECK(!findCached(cache,hash,"*#images/ui/inventory/background.pn"));
    char buffer[]="time\b16\b0xff0000ff\b0xffffffff\b";
    auto* first=new Widget{buffer};
    const auto code=keyHash({buffer,sizeof(buffer)-1});
    CHECK(code==keyHash(buffer));
    cache.emplace(code,first);
    buffer[11]='1';
    CHECK(!findCached(cache,code,buffer));
    CHECK(findCached(cache,code,first->getName())==first);
    cache.erase(code);
    delete first;
    CHECK(!findCached(cache,code,buffer));
    cache.clear();
    CHECK(!findCached(cache,hash,image.getName()));
}
static void engineTest()
{
    using namespace engine;
    Pass pass;
    pass.visits=5;
    pass.restarts=1;
    pass.start=500;
    pass.add(Pass::Monster,100);
    pass.add(Pass::Monster,300);
    pass.add(Pass::Other,50);
    char text[232];
    CHECK(!pass.format(text,8,48,3,1500,5000000));
    CHECK(!pass.format(text,sizeof text,48,3,1500,0));
    CHECK(pass.format(text,sizeof text,48,3,1500,5000000));
    CHECK(!strcmp(text,"BNY_ENTITY t=48 floor=3 us=200 visits=5 restarts=1 2,80 0,0 0,0 0,0 0,0 1,10\n"));
    using namespace std::chrono;
    auto at=[](int n){return Stamp{}+microseconds(n);};
    struct {
        Stamp t1StartLoop,t21PostHandleMessages,t2PostEvents,t3SteamCallbacks,t10FrameLimiter,t11End;
        Stamp eventsT1,eventsT2,eventsT3,eventsT4,eventsT5,eventsT6;
        Stamp drawWorldT1,drawWorldT2,drawWorldT3,drawWorldT4,drawWorldT5,drawWorldT6;
        Stamp t5MainDraw,t6Messages,t7Inputs,t8Status,t9GUI;
    } d{at(100),at(110),at(300),at(310),at(800),at(1100),
        at(130),at(140),at(150),at(160),at(170),at(180),
        at(320),at(330),at(340),at(350),at(360),at(380),
        at(400),at(500),at(540),at(550),at(600)};
    Profiler p;
    auto &w=p.work;
    w.tickStart=at(120);
    w.tick(d,at(190));
    w.tickStart=at(200);
    w.tick(d,at(220)); // stale sub-timers must not contribute
    CHECK(w.ticks==2 && w.logic==90);
    for(unsigned part:w.events) CHECK(part==10);
    w.camera(d,at(370));
    for(unsigned part:w.view) CHECK(part==10);
    w.beginSwap=at(820);
    w.endSwap=at(970);
    w.beforeLimit=at(980);
    w.afterLimit=at(1050);
    w.images={123,2,1,40};
    w.text={36,0,2,77};
    Cache sample;
    { BuildTimer timer{sample}; }
    CHECK(sample.builds==1);
    static unsigned count=0;
    auto check=[](const char *s) {
        CHECK(strstr(s,"total=1000 ticks=2,0 outer=10,190,10,490 logic=90,10,10,10,10,10,10,10 "));
        CHECK(strstr(s,"camera=1,60,10,10,10,10 hud=100,40,10,50,200 swap=20,150,10,70,50"));
        CHECK(strstr(s," ui=123,2,1,40,36,0,2,77\n"));
        ++count;
    };
    for(unsigned i=0;i<=60;++i) p.finish(d,i,false,i,check);
    CHECK(count==10);
    p.finish(d,60,false,60,check);
    CHECK(count==10);
    p.finish(d,61,true,61,check);
    CHECK(count==11);
    for(unsigned i=62;i<40000;++i) p.finish(d,i,true,i,check);
    CHECK(count==1024);
    p.work={};
    CHECK(!w.images.hits && !w.images.builds && !w.text.hits && !w.text.buildUs);
}
int main(int argc,char **)
{
    lookupTest();
    engineTest();
    detail::Recorder recorder;
    detail::Sample s{15000,UINT32_MAX-2,{}, {200000000,180000000}};
    auto &g=s.stats;
    g.localCapacity=245366784;
    g.localBytes=26000000;
    g.draws=UINT32_MAX-1;
    CHECK(!recorder.begin("bad id","debug","game",42,emit,"default",1280,720,s));
    CHECK(recorder.begin("test","debug","game",42,emit,"hdr=off",1280,720,s,
                         argc>1 ? 6 : detail::maxFrames));
    CHECK(!recorder.begin("test","debug","game",42,emit,"hdr=off",1280,720,s));
    auto add=[&](Phase phase,uint64_t us,unsigned ticks,unsigned draws) {
        s.now+=us; s.tick+=ticks;
        g.draws+=draws; g.triangles+=draws*2; ++g.uploads; ++g.waits;
        g.waitUs+=us/4;
        g.textureBytes+=2048;
        g.localBytes+=2048;
        g.peakTextureBytes=g.textureBytes+1024;
        s.memory.available-=1024;
        recorder.push(phase,s);
    };
    add(Phase::Loading,2000000,0,3);
    CHECK(recorder.frameNumber()==1);
    add(Phase::Menu,20000,1,2);
    add(Phase::Quiet,20000,1,8);
    add(Phase::Quiet,40000,2,9);
    add(Phase::Combat,60000,3,10);
    add(Phase::Late,100000,5,11);
    s.memory={};
    add(Phase::Active,20000,1,12);
    s.memory={200000000,179000000};
    add(Phase::Capture,4300000000ull,0,0);
    add(Phase::Loading,20000,0,1);
    s.tick=0;
    add(Phase::Paused,40000,0,0);
    add(Phase::Paused,20000,0,0);
    recorder.finish();
    recorder.finish();
    CHECK(!recorder.active() && !recorder.frameNumber());
    if (argc==1) {
        static size_t totalBytes=0;
        const auto countBytes=[](const char *line) {
            CHECK(strlen(line) < 238);
            totalBytes+=strlen(line);
        };
        CHECK(recorder.begin("0123456789abcdef","debug","game",42,countBytes,"default",1280,720,s));
        for(unsigned i=0;i<detail::maxFrames+100;++i) add(Phase::Active,150000,7,50);
        recorder.finish();
        CHECK(totalBytes<=detail::maxBytes && totalBytes>detail::maxBytes-2048);
        totalBytes=0;
        CHECK(!recorder.begin("test","debug","soaksmoke",42,countBytes,"default",1280,720,s,
                              detail::soakFrames));
        CHECK(recorder.begin("0123456789abcdef","debug","soak",42,countBytes,"default",1280,720,s,
                             detail::soakFrames));
        for(unsigned i=0;i<detail::soakFrames;++i) add(Phase::Active,16667,1,1);
        CHECK(recorder.frameNumber()==detail::soakFrames);
        add(Phase::Active,16667,1,1);
        CHECK(!recorder.frameNumber());
        recorder.finish();
        CHECK(totalBytes>detail::maxBytes && totalBytes<=detail::soakBytes);
    }
}
#endif
