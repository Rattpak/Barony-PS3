#pragma once
#include <cstdint>
#include <cstdio>

#ifdef __PPU__
#include <sys/systime.h>
#include <ppu-asm.h>
#endif

namespace barony::metrics::engine {
// Keep traversal overhead separate from behavior calls. An entity may
// destroy itself, so retain the category and never touch it on return.
struct Pass {
    enum Group { Monster, Player, Item, Decoration, Circuit, Other, Count };
    struct Cost { unsigned calls{}; uint64_t ticks{}; };
    Cost costs[Count]{};
    unsigned visits{}, restarts{};
    uint64_t start{};
    void add(Group group, uint64_t duration) {
        ++costs[group].calls;
        costs[group].ticks += duration;
    }
    bool format(char* line, size_t size, unsigned tick, int level, uint64_t end, uint64_t hz) const {
        if (!hz || end < start) return false;
        auto us = [hz](uint64_t dt) { return unsigned(dt * 1000000 / hz); };
        int n = std::snprintf(line,size,"BNY_ENTITY t=%u floor=%d us=%u visits=%u restarts=%u",
            tick,level,us(end-start),visits,restarts);
        if(n<0 || size_t(n)>=size) return false;
        for (const auto& cost : costs) {
            int w = std::snprintf(line+n,size-n," %u,%u",cost.calls,us(cost.ticks));
            if (w<0 || size_t(w)>=size-size_t(n)) return false;
            n+=w;
        }
        if(size_t(n)+2>size) return false;
        line[n++]='\n';
        line[n]=0;
        return true;
    }
};

#ifdef __PPU__
inline bool sampleEntities(unsigned tick) {
    // A prime stride avoids always sampling the same phase of 50 Hz logic.
    static const bool enabled=[] {
        auto* file=std::fopen("/app_home/entity-trace.txt","rb");
        if(!file) return false;
        bool value=std::fgetc(file)=='1';
        std::fclose(file);
        return value;
    }();
    return enabled && tick%47==1;
}
inline void runMeasured(Pass& pass, Entity* entity) {
    auto action=entity->behavior;
    auto group=action==actMonster?Pass::Monster :
        action==actPlayer || action==actPlayerLimb ? Pass::Player :
        action==actItem?Pass::Item :
        action==actFlame || action==actTorch ? Pass::Decoration :
        action==actCircuit || action==actSwitch ? Pass::Circuit : Pass::Other;
    uint64_t stamp=__gettime();
    action(entity);
    pass.add(group,__gettime()-stamp);
}
inline void finishPass(const Pass& pass,unsigned tick,int level) {
    const auto end=__gettime();
    static const uint64_t hz=sysGetTimebaseFrequency();
    char line[232];
    if(pass.format(line,sizeof line,tick,level,end,hz)) barony::platform::log(line);
}
#endif
}
