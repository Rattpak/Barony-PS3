#include "../voice.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
using namespace barony::audio;

int main() {
    static Voice a,b;
    Gains gains;
    gains.set(Music,.5f);
    gains.set(Gameplay,1.f);
    constexpr auto n=Voice::capacity;
    assert(a.claim() && !a.claim() && b.claim());
    a.request(0,Music,1.f,1.f,false);
    b.request(1,Gameplay,.5f,1.f,true);
    float out[8]{};
    a.mix(out,4,gains,false);
    assert(!out[0] && !out[1]);
    a.read=n-2;
    a.written=n+1;
    a.pcm[2*n-4]=1;
    a.pcm[2*n-3]=-1;
    a.pcm[2*n-2]=.5f;
    a.pcm[2*n-1]=-.5f;
    a.pcm[0]=1;
    a.pcm[1]=.5f;
    b.pcm[0]=.5f;
    b.pcm[1]=.5f;
    b.written=1;
    a.phase=Playing;
    b.phase=Finishing;
    a.mix(out,4,gains,true);
    b.mix(out,4,gains,true);
    assert(a.read==n-2 && b.read==0);
    a.mix(out,4,gains,false);
    b.mix(out,4,gains,false);
    assert(out[0]==.75f && out[1]==0 && out[2]==.25f && out[3]==-.25f);
    assert(out[4]==.5f && out[5]==.25f && !out[6] && !out[7]);
    assert(a.read==n+1 && !a.claim() && b.claim());
    a.phase=Finishing;
    a.mix(out,4,gains,false);
    assert(a.claim());
    gains.set(Gameplay,0.f);
    b.request(1,Gameplay,1,1,false);
    b.phase=Finishing; b.read=0;
    b.mix(out,4,gains,false);
    assert(b.claim() && out[0]==.75f && out[1]==0);
    std::puts("PASS ring wrap, overlap, stereo, pause, silence, volume and voice reuse");
}
