"""Exercise the mixer on a host with g++ and no PS3 or game assets."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
// The test advances the decoder and output itself. No wall clock or threads.
using sys_ppu_thread_t = unsigned;
constexpr int THREAD_JOINABLE=1;
int sysThreadCreate(sys_ppu_thread_t*,void(*)(void*),void*,int,int,int,char*) { return 0; }
void sysThreadExit(int) {}
void sysThreadJoin(sys_ppu_thread_t,uint64_t*) {}
void sysUsleep(int) {}
uint64_t sysGetSystemTime() { return 0; }
#include "mixer.cpp"
#include "limiter.hpp"

extern "C" BaronyPath barony_lookup(const char*,char*,size_t,uint32_t*) { return BARONY_FILE; }
namespace barony::platform {
std::string output;
void log(const char* s) { output+=s; }
}
namespace barony::audio {
const char* currentAudioTheme() { return ""; }
const char* chooseMusic() { return "music/test.ogg"; }
bool startOutput(void (*)(float*,unsigned)) { return true; }
void stopOutput() {}
unsigned outputBlocks() { return 0; }
unsigned underruns() { return 0; }

static unsigned opens=0, peaks=0;
static bool preparing=false;
static StereoLimiter<256> limiter;
Decoder::~Decoder() {}
void Decoder::close() {}
bool Decoder::open(const char* path) {
    if (preparing) return true;
    if (!std::strncmp(path,"music/",6)) return true;
    ++opens;
    // Consume 64 ms of audio during every uncached open. A full ring lasts
    // about 341 ms, so a batch of 20 uninterrupted opens starves playback.
    for (int n=0;n<12;++n) {
        float pcm[512]{};
        render(pcm,256);
        if (pcm[0]>1.f) ++peaks;
        limiter.process(pcm);
        for (int i=0;i<512;i+=2) {
            assert(pcm[i]>=0.f && pcm[i]<=.98001f && pcm[i+1]==-.5f*pcm[i]);
            if (opens>1 || n>0) assert(pcm[i]>0.f);
        }
    }
    return true;
}
unsigned Decoder::read(float* dst,unsigned frames,bool) {
    if (preparing) frames=std::min(frames,513u);
    for (unsigned i=0;i<frames;++i) {
        dst[2*i]=.5f;
        dst[2*i+1]=-.25f;
    }
    return frames;
}
}

int main() {
    using namespace barony::audio;
    volume(1,1,1,1,1,1);
    desired.store(chooseMusic());
    for (unsigned i=0;i<20;++i) {
        std::snprintf(paths[i],sizeof paths[i],"sound/%u.ogg",i);
        assert(fx[i].v.claim());
        fx[i].v.request(i,Gameplay,1.f,1.f,false);
    }
    // A memory hit must play on the first pass, even while the music ring
    // is filling and all 20 uncached requests are waiting.
    auto& hit=fx[20];
    assert(hit.v.claim());
    hit.v.request(20,Ambient,1,1,true);
    hit.clip={paths[20],nullptr};
    hit.cachedFrames=256;
    for (unsigned pass=0;pass<128 && opens<20;++pass) {
        auto before=opens;
        assert(serviceStreams(nullptr));
        assert(opens<=before+1);
        if (!pass) assert(hit.v.phase.load()==Finishing && !opens);
    }
    assert(opens==20 && peaks && !song.v.shortBlocks);
    for (auto& s:fx) assert(!s.v.shortBlocks);
    std::puts("PASS 20 delayed opens, cached playback, no music or effect starvation");

    // All 20 gameplay streams are busy. Twenty-eight close-range simultaneous
    // damage sounds still leave four local slots for menu feedback.
    preparing=true;
    count=256;
    for(unsigned i=0;i<count;++i) std::snprintf(paths[i],sizeof paths[i],"sound/%u.ogg",i);
    while(!bank.done()) bank.prepare("/",paths,count,nullptr);
    preparing=false;
    assert(bank.ready==26);
    running=1;
    for(unsigned i=0;i<28;++i) effect(28,255,Gameplay,.5f,.5f,true);
    for(unsigned i=0;i<4;++i) effect(137,255,Notification);
    assert(accepted==32 && directHits==32 && !dropped);
    effect(29,255,Gameplay,.5f,.5f,true);
    assert(dropped==1 && nearMisses==1);
    float out[512]{};
    auto mix=[&](bool pause) {
        std::fill_n(out,512,0.f);
        for(auto& s:direct) s.mix(out,256,gains,pause);
    };
    mix(true);  // UI advances while spatial voices wait
    assert(out[0]==2.f && out[1]==-1.f);
    mix(false);
    assert(out[0]==9.f && out[511]==-4.5f);
    mix(false);
    assert(out[0]==9.f && out[2]==7.f && out[511]==-3.5f);
    mix(false);
    assert(out[0]==7.f && out[2]==0.f);
    for (auto& s:direct) assert(s.phase==Idle);
    effect(30,255,Gameplay,.5f,.5f,true);
    assert(directHits==33 && opens==20);
    stop();
    for (auto& s:direct) assert(s.phase==Idle);
    assert(barony::platform::output.find("BNY_EFFECTS accepted=33 dropped=1 ambience_full=0 ready=26 hits=33\n"
                                         "BNY_BANK_PLAYBACK direct=33\n")!=std::string::npos);
    std::puts("PASS 32 overlapping bank voices with occupied streams, UI reserve, pause and reuse");

    float block[512];
    for (int i=0;i<32;++i) {
        std::fill_n(block,512,.25f);
        limiter.process(block);
        for (float sample:block) assert(std::fabs(sample)<=.98001f);
    }
    for (float sample:block) assert(sample==.25f);
    // An onset on the very first frame of a block must not clip.
    block[0]=-8.f;
    block[1]=4.f;
    limiter.process(block);
    assert(block[0]==.25f && block[510]<.04f);
    std::fill_n(block,512,0.f);
    limiter.process(block);
    assert(std::fabs(block[0]+.98f)<.00001f && block[1]==-.5f*block[0]);
    std::puts("PASS stereo peak limiting, block-edge transient and unity recovery");
}
"""


if __name__ == "__main__":
    audio = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as path:
        root = Path(path)
        (root / "sys").mkdir()
        for name in ("thread.h", "systime.h"):
            (root / "sys" / name).touch()
        (root / "check.cpp").write_text(FIXTURE)
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror",
                        "-DBARONY_PS3_DEBUG_PROFILE", "-fsanitize=address,undefined", "-no-pie",
                        "-I.", "-I", str(audio), "check.cpp", "-o", "check"], cwd=root, check=True)
        subprocess.run(["./check"], cwd=root, timeout=10, check=True)
