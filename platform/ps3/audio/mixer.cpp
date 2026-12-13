#include "voice.hpp"
#include "decoder.hpp"
#include "music.hpp"
#include "output.hpp"
#include <sys/thread.h>
#include <sys/systime.h>
#include <cstdio>
#include <cstring>
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "../game.hpp"
#endif

namespace barony::audio {
namespace {
constexpr unsigned effects=12;
constexpr unsigned maxSounds=1024;
char paths[maxSounds][128];
char directory[512];
unsigned count;
Gains gains;
std::atomic<unsigned> running{0};
std::atomic<const char*> desired{nullptr};
sys_ppu_thread_t thread;
unsigned errors, decoded, changes;
struct Stream {
    Voice v;
    Decoder decoder;
    unsigned cachedId=maxSounds, cachedFrames=0;
    const char* track=nullptr;
    void finish() {
        decoder.close();
        v.phase.store(Finishing);
    }
    bool service(bool music) {
        auto phase=v.phase.load();
        const auto next=music ? desired.load() : nullptr;
        if (music && phase==Idle && next!=track) {
            track=next;
            if (!next || !v.claim()) return false;
            v.request(0,Music,.62f,.62f,false);
            phase=Requested;
        }
        if (phase!=Requested && phase!=Playing) return false;
        if (music && track!=next) { finish(); return true; }
        if (phase==Requested) {
            v.read.store(0);
            v.written.store(0);
            if (!music && cachedFrames && cachedId==v.id) {
                v.written.store(cachedFrames);
                v.phase.store(Finishing);
                return true;
            }
            cachedFrames=0;
            char file[768];
            const int n=std::snprintf(file,sizeof file,"%s%s", directory, music?track:paths[v.id]);
            if (n<1 || n>=int(sizeof file) || !decoder.open(file)) {
                ++errors;
                v.phase.store(Idle);
                return false;
            }
            if (music) ++changes;
        }
        auto w=v.written.load();
        auto available=w-v.read.load();
        if (available>Voice::capacity-2048) return false;
        const bool repeat=music && std::strcmp(track,"sound/Death.ogg")!=0 &&
            std::strcmp(track,"sound/ui/StoryMusicV3.ogg")!=0 && std::strcmp(track,"music/endgame.ogg")!=0;
        const unsigned n=decoder.read(v.pcm+(w&(Voice::capacity-1))*2,2048,repeat);
        w+=n;
        v.written.store(w);
        decoded+=n;
        if(n<2048) {
            if(!music && w<=Voice::capacity) { cachedId=v.id; cachedFrames=w; }
            if (!w || repeat) ++errors;
            finish();
        } else if(phase==Requested) v.phase.store(Playing);
        return true;
    }
};
Stream song, fx[effects];

void worker(void*) {
    while (running.load()) {
        bool work=song.service(true);
        for(auto& s:fx) {
            if (!running.load()) break;
            work=s.service(false) || work;
        }
        sysUsleep(work?100:2000);
    }
    song.decoder.close();
    for (auto& s:fx) s.decoder.close();
    sysThreadExit(0);
}

void render(float* stereo,unsigned frames) {
    const bool paused=gains.paused.load();
    song.v.mix(stereo,frames,gains,paused);
    for(auto& s:fx) s.v.mix(stereo,frames,gains,paused);
    for(unsigned i=0;i<frames*2;++i) {
        float x=stereo[i];
        stereo[i]=x>1.f ? 1.f : x < -1.f ? -1.f : x;
    }
}
bool loadNames(const char* root) {
    if(!root || !*root || std::strlen(root)>=sizeof directory-1) return false;
    std::strcpy(directory,root);
    if (directory[std::strlen(directory)-1]!='/') std::strcat(directory,"/");
    char path[544];
    std::snprintf(path,sizeof path,"%ssound/sounds.txt",directory);
    auto* file=std::fopen(path,"rb");
    if (!file) return false;
    count=0;
    bool valid=true;
    char line[256];
    while(std::fgets(line,sizeof line,file)) {
        line[std::strcspn(line,"\r\n")]=0;
        if(count==maxSounds || std::strlen(line)>=sizeof paths[0] ||
           std::strncmp(line,"sound/",6) || std::strstr(line,"..")) {valid=false;break;}
        std::strcpy(paths[count++],line);
    }
    valid=valid && count!=0 && !std::ferror(file);
    std::fclose(file);
    return valid;
}
}

bool start(const char* root) {
    if(running.load() || !loadNames(root) || !startOutput(render)) return false;
    char name[]="Barony Vorbis";
    running.store(true);
    if(sysThreadCreate(&thread,worker,nullptr,1001,512*1024,THREAD_JOINABLE,name)) {
        running.store(false);
        stopOutput();
        return false;
    }
    return true;
}
void volume(float master,float music,float gameplay,float ambient,float environment,float notification) {
    gains.set(Music,master*music);
    gains.set(Gameplay,master*gameplay);
    gains.set(Ambient,master*ambient);
    gains.set(Environment,master*environment);
    gains.set(Notification,master*notification);
}
void effect(unsigned id,unsigned level,Bus bus,float left,float right,bool spatial) {
    if(!running.load() || id>=count || !level || bus>=Buses) return;
    const auto* music=desired.load();
    if (id==209 && music && !std::strcmp(music,"sound/Death.ogg")) return;
    const float amount=level/255.f;
    for(unsigned i=0;i<effects;++i) {
        auto& v=fx[(id+i)%effects].v;
        if(v.claim()) {
            v.request(id,bus,amount*left,amount*right,spatial);
            return;
        }
    }
}
void update(bool paused) {
    if(!running.load()) return;
    gains.paused.store(paused);
    static uint64_t last=0;
    const auto now=sysGetSystemTime();
    if(now-last>=250000) {
        last=now;
        desired.store(chooseMusic());
    }
}
void stop() {
    if(!running.exchange(false)) return;
    uint64_t result=0;
    sysThreadJoin(thread,&result);
    stopOutput();
#ifdef BARONY_PS3_DEBUG_PROFILE
    char line[160];
    std::snprintf(line,sizeof line,"BNY_AUDIO names=%u tracks=%u decoded=%u errors=%u blocks=%u late=%u\n",
        count,changes,decoded,errors,outputBlocks(),underruns());
    barony::platform::log(line);
#endif
}
}
