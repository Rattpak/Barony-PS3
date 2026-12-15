#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>

namespace barony::metrics::engine {
using Clock=std::chrono::high_resolution_clock;
using Stamp=Clock::time_point;
inline unsigned us(Stamp a,Stamp b) {
    using namespace std::chrono;
    if(b<=a) return 0;
    const auto n=duration_cast<microseconds>(b-a).count();
    return n>UINT32_MAX ? UINT32_MAX : unsigned(n);
}

// Optional frame-local times in DebugStats can retain stamps from the
// previous tick or camera. Reject a broken interval instead of double counting.
inline unsigned span(Stamp start,Stamp a,Stamp b,Stamp end) {
    return start<=a && b<=end ? us(a,b) : 0;
}
struct Cache {
    unsigned hits=0,misses=0,builds=0,buildUs=0;
};
// The lookup path only increments a counter. Read the clock on the much
// less frequent image load or text render, including re-population.
struct BuildTimer {
    Cache& cache;
    Stamp start=Clock::now();
    ~BuildTimer() {
        ++cache.builds;
        cache.buildUs+=us(start,Clock::now());
    }
};
struct Work {
    unsigned ticks=0,dropped=0,logic=0,events[7]{};
    unsigned cameras=0,view[4]{};
    Cache images,text;
    Stamp tickStart{},beginSwap{},endSwap{},beforeLimit{},afterLimit{};
    template<class Stats> void tick(const Stats& d,Stamp end=Clock::now()) {
        ++ticks;
        logic+=us(tickStart,end);
        const Stamp p[]={tickStart,d.eventsT1,d.eventsT2,d.eventsT3,
                         d.eventsT4,d.eventsT5,d.eventsT6,end};
        for(int i=0;i<7;++i) events[i]+=span(tickStart,p[i],p[i+1],end);
    }
    template<class Stats> void camera(const Stats& d,Stamp end=Clock::now()) {
        ++cameras;
        const Stamp p[]={d.drawWorldT2,d.drawWorldT3,d.drawWorldT4,d.drawWorldT5,end};
        for(int i=0;i<4;++i) view[i]+=span(p[0],p[i],p[i+1],end);
    }
};
struct Profiler {
    Work work;
    unsigned last=0,frames=0,lines=0,stalls=0;
    bool wasMenu=false;
    template<class Stats>
    void finish(const Stats& d,unsigned tick,bool menu,unsigned frame,void(*emit)(const char*)) {
        if(!emit || !frame || frame<=last || lines>=1024) return;
        if(menu!=wasMenu || (last && frame!=last+1)) frames=0;
        wasMenu=menu;
        last=frame;
        const auto start=d.t1StartLoop, end=d.t11End;
        const unsigned total=us(start,end);
        ++frames;
        if(frames>8 && frames%30 && (menu || !work.ticks || (tick-1)%100>=work.ticks)) {
            // First-use uploads can stall a slide for two or three refreshes
            // without ever reaching the general 100 ms stall threshold.
            const bool burst = !menu && total >= 20000 && work.images.builds + work.text.builds >= 8;
            if((total<100000 && !burst) || stalls>=256) return;
            ++stalls;
        }
        auto part=[&](Stamp a,Stamp b){return span(start,a,b,end);};
        const auto& w=work;
        const auto *e=w.events, *v=w.view;
        const auto &images=w.images, &text=w.text;
        char line[512];
        const int length=std::snprintf(line,sizeof(line),
           "BNY_LOOP f=%u t=%u menu=%u total=%u ticks=%u,%u outer=%u,%u,%u,%u "
           "logic=%u,%u,%u,%u,%u,%u,%u,%u camera=%u,%u,%u,%u,%u,%u "
           "hud=%u,%u,%u,%u,%u swap=%u,%u,%u,%u,%u ui=%u,%u,%u,%u,%u,%u,%u,%u\n",
           frame,tick,unsigned(menu),total,w.ticks,w.dropped,
           part(start,d.t21PostHandleMessages),part(d.t21PostHandleMessages,d.t2PostEvents),
           part(d.t2PostEvents,d.t3SteamCallbacks),part(d.t3SteamCallbacks,d.t10FrameLimiter),
           w.logic,e[0],e[1],e[2],e[3],e[4],e[5],e[6],
           w.cameras,part(d.drawWorldT1,d.drawWorldT6),v[0],v[1],v[2],v[3],
           part(d.t5MainDraw,d.t6Messages),part(d.t6Messages,d.t7Inputs),
           part(d.t7Inputs,d.t8Status),part(d.t8Status,d.t9GUI),part(d.t9GUI,d.t10FrameLimiter),
           part(d.t10FrameLimiter,w.beginSwap),part(w.beginSwap,w.endSwap),
           part(w.endSwap,w.beforeLimit),part(w.beforeLimit,w.afterLimit),part(w.afterLimit,end),
           images.hits,images.misses,images.builds,images.buildUs,
           text.hits,text.misses,text.builds,text.buildUs);
        if(length>0 && length<int(sizeof(line))) {
            emit(line);
            ++lines;
        }
    }
};
inline Profiler loop;
}
