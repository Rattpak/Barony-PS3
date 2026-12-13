#include "voice.hpp"
#include "effects.hpp"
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
constexpr unsigned maxSounds=1024;
char paths[maxSounds][128];
char directory[512];
unsigned count;
Gains gains;
std::atomic<unsigned> running{0};
std::atomic<const char*> desired{nullptr};
std::atomic<const char*> themeDirectory{nullptr};
sys_ppu_thread_t thread, preloadThread;
bool preloadStarted;
unsigned errors, decoded, changes;
EffectBank bank;
#ifdef BARONY_PS3_DEBUG_PROFILE
std::atomic<unsigned> accepted{0}, dropped{0}, ambientFull{0};
std::atomic<unsigned> nearMisses{0}, farMisses{0}, localMisses{0};
unsigned warmHits;
#endif
struct Stream {
    Voice v;
    Decoder decoder;
    const WarmEffect* warm=nullptr;
    unsigned cachedFrames=0;
    Clip clip;
    void reset() {
        v.phase.store(Idle);
        warm=nullptr;
        cachedFrames=0;
        clip={};
    }
    void finish() {
        decoder.close();
        v.phase.store(Finishing);
    }
    bool service(bool music, const char* theme) {
        auto phase=v.phase.load();
        if (!music && phase!=Requested && phase!=Playing) return false;
        const Clip next{music ? desired.load() : paths[v.id], theme};
        if (music && phase==Idle && !(next==clip)) {
            if (!next.name || !v.claim()) return false;
            v.request(0,Music,.62f,.62f,false);
            phase=Requested;
        }
        if (phase!=Requested && phase!=Playing) return false;
        if (music && phase==Playing && !(clip==next)) { finish(); return true; }
        if (phase==Requested) {
            v.read.store(0);
            v.written.store(0);
            if (!music && cachedFrames && clip==next) {
                v.written.store(cachedFrames);
                v.phase.store(Finishing);
                return true;
            }
            cachedFrames=0;
            clip=next;
            warm=music ? nullptr : bank.find(clip);
            const char* prefix=warm ? nullptr : clip.open(directory,decoder);
            if (!warm && !prefix) {
                ++errors;
                v.phase.store(Idle);
                return false;
            }
#ifdef BARONY_PS3_DEBUG_PROFILE
            if (warm) ++warmHits;
#endif
            if (music) {
                ++changes;
#ifdef BARONY_PS3_DEBUG_PROFILE
                char line[192];
                std::snprintf(line,sizeof line,"BNY_MUSIC %s%s\n",prefix,clip.name);
                barony::platform::log(line);
#endif
            }
        }
        auto w=v.written.load();
        auto available=w-v.read.load();
        if (available>Voice::capacity-2048) return false;
        const auto* track=clip.name;
        const bool repeat=music && std::strcmp(track,"sound/Death.ogg")!=0 &&
            std::strcmp(track,"sound/ui/StoryMusicV3.ogg")!=0 && std::strcmp(track,"music/endgame.ogg")!=0;
        auto* dst=v.pcm+(w&(Voice::capacity-1))*2;
        const unsigned n=warm ? warm->read(dst,w,2048) : decoder.read(dst,2048,repeat);
        w+=n;
        v.written.store(w);
        decoded+=n;
        if(n<2048) {
            if(!music && w<=Voice::capacity) cachedFrames=w;
            if (!w || repeat) ++errors;
            finish();
        } else if(phase==Requested) v.phase.store(Playing);
        return true;
    }
};
Stream song, fx[EffectSlots::count];

// A slow disk read during warmup must not delay music or active effects.
// No consumer waits for this optional worker. Entries live until shutdown.
void preload(void*) {
    while (running.load() && !bank.done()) {
        bank.prepare(directory,paths,count,themeDirectory.load());
        sysUsleep(1000);
    }
    sysThreadExit(0);
}

void worker(void*) {
    while (running.load()) {
        const auto* theme=themeDirectory.load();
        bool work=song.service(true,theme);
        for(auto& s:fx) {
            if (!running.load()) break;
            work=s.service(false,theme) || work;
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
    themeDirectory.store(currentAudioTheme());
    running.store(true);
    if(sysThreadCreate(&thread,worker,nullptr,1001,512*1024,THREAD_JOINABLE,name)) {
        running.store(false);
        stopOutput();
        return false;
    }
    char warmName[]="Barony SFX";
    preloadStarted=!sysThreadCreate(&preloadThread,preload,nullptr,1500,512*1024,THREAD_JOINABLE,warmName);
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
    [[maybe_unused]] const bool played=EffectSlots::assign(id,level,bus,spatial,left,right,[&](unsigned slot) {
        auto& v=fx[slot].v;
        if (!v.claim()) return false;
        v.request(id,bus,amount*left,amount*right,spatial);
        return true;
    });
#ifdef BARONY_PS3_DEBUG_PROFILE
    if (bus==Ambient || bus==Environment) {
        if (!played) ++ambientFull;
    } else if (played) ++accepted;
    else {
        ++dropped;
        if (!spatial) ++localMisses;
        else if (left*left+right*right >= .5f) ++nearMisses;
        else ++farMisses;
    }
#endif
}
void update(bool paused) {
    if(!running.load()) return;
    gains.paused.store(paused);
    static uint64_t last=0;
    const auto now=sysGetSystemTime();
    if(now-last>=250000) {
        last=now;
        themeDirectory.store(currentAudioTheme());
        desired.store(chooseMusic());
    }
}
void stop() {
    if(!running.exchange(false)) return;
    uint64_t result=0;
    sysThreadJoin(thread,&result);
    stopOutput();
    if (preloadStarted) sysThreadJoin(preloadThread,&result);
#ifdef BARONY_PS3_DEBUG_PROFILE
    char line[160];
    std::snprintf(line,sizeof line,"BNY_EFFECT_MISSES local=%u nearby=%u distant=%u\n",
        localMisses.load(),nearMisses.load(),farMisses.load());
    barony::platform::log(line);
    std::snprintf(line,sizeof line,"BNY_EFFECTS accepted=%u dropped=%u ambience_full=%u ready=%u hits=%u\n",
        accepted.load(),dropped.load(),ambientFull.load(),bank.ready.load(),warmHits);
    barony::platform::log(line);
    std::snprintf(line,sizeof line,"BNY_AUDIO names=%u tracks=%u decoded=%u errors=%u blocks=%u late=%u\n",
        count,changes,decoded,errors,outputBlocks(),underruns());
    barony::platform::log(line);
#endif
    song.reset();
    for (auto& s:fx) s.reset();
    desired.store(nullptr);
    bank.clear();
}
}
