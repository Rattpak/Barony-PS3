// Standalone host test. Build with C++17 and -pthread.
#include "../effects.hpp"
#include <cassert>
#include <thread>

using namespace barony::audio;
namespace {
std::atomic<bool> blocked{true}, entered{false};
char names[256][12];
constexpr char theme[] = "themes/merry/";
}

extern "C" BaronyPath barony_lookup(const char*, char*, size_t, uint32_t*) {
    return BARONY_FILE;
}

struct Decoder::State { unsigned at=0, end=0; };
Decoder::~Decoder() { close(); }
void Decoder::close() { delete state; state=nullptr; }
bool Decoder::open(const char* path) {
    close();
    if (std::strstr(path,"/137.ogg")) return false;
    state=new State;
    state->end=std::strstr(path,"/21.ogg") ? 257 :
               std::strstr(path,"/22.ogg") ? 2048 :
               std::strstr(path,"/81.ogg") ? 245280 :
               std::strstr(path,"/82.ogg") ? 2000000 : 513;
    return true;
}
unsigned Decoder::read(float* dst, unsigned count, bool repeat) {
    assert(state && !repeat);
    const auto n=std::min(count,state->end-state->at);
    for (unsigned i=0; i<n; ++i) {
        dst[2*i]=float(state->at+i+1);
        dst[2*i+1]=-dst[2*i];
    }
    state->at+=n;
    if (state->end==245280 && blocked.load()) {
        entered.store(true);
        while(blocked.load()) std::this_thread::yield();
    }
    return n;
}

int main() {
    bool busy[EffectSlots::count]{};
    auto play=[&](unsigned id, Bus bus, float gain, unsigned volume=32) {
        return EffectSlots::assign(id,volume,bus,true,gain,gain,[&](unsigned slot){
            assert(slot<EffectSlots::count);
            if (busy[slot]) return false;
            return busy[slot]=true;
        });
    };
    for (unsigned i=0; i<64; ++i) {
        assert(play(149,Ambient,1)==(i<2));
        assert(play(133,Ambient,1)==(i<2));
        assert(play(135,Environment,1)==(i==0));
        assert(play(155,Environment,1)==(i==0));
    }
    assert(play(133,Ambient,1,128)); // fire wave
    for (unsigned i=0; i<EffectSlots::shared; ++i) assert(play(300+i,Gameplay,.1f));
    assert(!play(300+EffectSlots::shared,Gameplay,.1f));
    for (unsigned id : {21,81,169,170,29,30,31,183}) assert(play(id,Gameplay,.5f));
    assert(!play(22,Gameplay,1));
    std::puts("PASS ambient and distant saturation, fire wave, door, gate and spell reservations");

    for(unsigned i=0;i<256;++i) std::snprintf(names[i],sizeof names[i],"%u.ogg",i);
    EffectBank bank;
    std::thread worker([&]{
        while(!bank.done()) bank.prepare("/",names,256,theme);
    });
    while(!entered.load()) std::this_thread::yield();
    assert(!bank.find({names[81],theme})); // delayed read cannot expose partial PCM
    auto check=[&](unsigned id,unsigned frames) {
        const auto* clip=bank.find({names[id],theme});
        assert(clip && clip->frames==frames && !bank.find({names[id],nullptr}));
        float out[4096];
        for(unsigned pos=0;pos<frames;pos+=2048) {
            auto n=clip->read(out,pos,2048);
            assert(n==std::min(2048u,frames-pos));
            for(unsigned i=0;i<n;++i)
                assert(out[i*2]==float(pos+i+1) && out[i*2+1]==-out[i*2]);
        }
        assert(!clip->read(out,frames,2048));
    };
    check(21,257);
    check(22,2048);
    blocked.store(false);
    for(unsigned i=0;i<32;++i) check(21,257);
    worker.join();
    check(81,245280);
    assert(!bank.find({names[82],theme})); // oversized
    assert(!bank.find({names[137],theme})); // unavailable
    check(139,513);
    bank.clear();
    assert(!bank.find({names[21],theme}));
    std::puts("PASS blocked preload, short, exact, long and oversized clips, miss and theme fallback");
}
