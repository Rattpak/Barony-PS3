#include "game.hpp"
#include "spu/dispatch.hpp"
#ifdef BARONY_PS3_DEVTOOL
#include "dev/bridge.hpp"
#endif
#ifdef BARONY_PS3_STORAGE_PROBE
#include "storage/probe.hpp"
#endif
#include "gpu/gpu.hpp"
#include "draw_backend.hpp"
#include "pad/pad.hpp"
#include "ui/cache.hpp"
#include "metrics/metrics.hpp"
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "metrics/heap.hpp"
#endif
#include "content/index.hpp"
#include <sys/process.h>
#include <sys/systime.h>
#include <sys/tty.h>
#include <sysutil/sysutil.h>
#include <sysutil/game.h>
#include <sysmodule/sysmodule.h>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <new>
#if !defined(NDEBUG) && __has_include("ps3_identity.h")
#include "ps3_identity.h"
#ifdef RUN_ID
#define BARONY_RUN
#endif
#endif
#if defined(NDEBUG) || defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_NATIVE_GAME)
#include "storage/profile.hpp"
#endif
#ifdef NDEBUG
#include "content/launch.hpp"
#endif
#ifdef BARONY_NATIVE_GAME
#include "storage/native_game.hpp"
#include "storage/startup.hpp"
#endif
#if defined(BARONY_DEBUG_HDD) || defined(NDEBUG)
#include "content/game_data.hpp"
#ifdef BARONY_DEBUG_HDD
#include <sys/file.h>
#include <fcntl.h>
#endif
#endif
SYS_PROCESS_PARAM(1001, 0x100000);
#ifdef BARONY_VALIDATOR
static constexpr uint32_t ticks=0;
#else
extern uint32_t ticks;
#endif
extern bool initialized, loading, intro, gamePaused;
// The legacy SDL driver is polled even with the virtual pad bridge. Its
// unconditional status message can split a TTY metrics record mid-write.
extern "C" int baronyJoystickPuts(const char* line) {
    return std::strcmp(line, "\tGot info") == 0 ? 0 : std::puts(line);
}
int baronyGame(int argc,char** argv);
namespace barony::platform {
namespace {
bool quit=false,failed=false,menu=false,done=false;
bool quietSample=false;
unsigned frames=0;
const char* captureStage=nullptr;
#if defined(BARONY_RUN) && defined(BARONY_PS3_DEBUG_PROFILE)
bool deferredLan=false;
#ifdef BARONY_NATIVE_GAME
bool deferredToast=false;
#endif
#endif
void systemEvent(u64 status,u64,void*){if(status==SYSUTIL_EXIT_GAME) quit=true;}
void tty(const char* str) {
    u32 wrote=0;
    sysTtyWrite(0,str,std::strlen(str),&wrote);
}
void finish(){
#ifdef BARONY_RUN
    if(done) return;
    done=true;
    metrics::finish();
    milestone("shutdown",false,"early exit");
    tty("BNY_END_" RUN_ID "\n");
#endif
}
}
void log(const char* line){
#ifndef NDEBUG
    tty(line);
#else
    (void)line;
#endif
}
void milestone(const char* stage,bool ok,const char* detail){
    if(!ok) failed=true;
#ifdef BARONY_RUN
    char msg[512];
    const int n=std::snprintf(msg,sizeof(msg),"BNY {\"run\":\"" RUN_ID "\",\"build\":\"" BUILD_ID
        "\",\"scenario\":\"" SCENARIO "\",\"seed\":%u,\"tick\":%u,\"stage\":\"%s\","
        "\"result\":\"%s\",\"detail\":\"%s\"}\n",unsigned(TEST_SEED),unsigned(ticks),stage,ok?"PASS":"FAIL",detail);
    if(n>0 && n<int(sizeof(msg))) tty(msg);
#endif
}
struct Memory { unsigned total,available; };
static int query(Memory* ptr) {
    lv2syscall1(352,(u64)ptr);
    return_to_user_prog(s32);
}
void memory(const char* stage){
#ifndef NDEBUG
    Memory mem{};
    auto stats=gpu::stats();
    char message[200];
    const int result=query(&mem);
    std::snprintf(message,sizeof message,"available=%u local=%u peakTextures=%u draws=%u errors=%u",
        mem.available,stats.localBytes,stats.peakTextureBytes,stats.draws,stats.failures);
    milestone(stage,result==0 && !stats.failures,message);
#if defined(BARONY_RUN) && defined(BARONY_PS3_DEBUG_PROFILE)
    if (result == 0) metrics::sampleHeap(RUN_ID,stage,unsigned(ticks),mem.available,tty);
#endif
#endif
}
#ifdef BARONY_PS3_DEBUG_PROFILE
const char* testName(){
#ifdef BARONY_RUN
    return SCENARIO;
#else
    return "play";
#endif
}
unsigned testSeed(){
#ifdef BARONY_RUN
    return TEST_SEED;
#else
    return 0;
#endif
}
bool scripted(){
    const auto name=testName();
    return !std::strcmp(name,"floor") || !std::strcmp(name,"reload")
        || !std::strcmp(name,"nativedeath") || !std::strcmp(name,"nativesave") || !std::strcmp(name,"nativereload")
        || !std::strcmp(name,"split") || !std::strcmp(name,"splitreload")
        || !std::strcmp(name,"quiet") || !std::strcmp(name,"tour")
        || !std::strcmp(name,"journey") || !std::strcmp(name,"walk") || !std::strcmp(name,"actions")
        || !std::strcmp(name,"survival") || !std::strcmp(name,"detour") || !std::strcmp(name,"citadel")
        || !std::strcmp(name,"battle")
        || !std::strcmp(name,"soaksmoke") || !std::strcmp(name,"soak")
        || !std::strcmp(name,"lan-host") || !std::strcmp(name,"lan-client");
}
void captureNext(const char* stage){captureStage=stage;}
bool holdQuietScene(){
    static const auto ready=sysGetSystemTime();
    static u64 started=0;
    static uint32_t firstTick=0;
    static unsigned firstFrame=0;
    const auto now=sysGetSystemTime();
    if(intro || loading || gamePaused || quit || failed) {
        quietSample=false;
        milestone("quiet_interrupted",false);
        return false;
    }
    if(now-ready<3000000) return true;
    if(!started) {
        firstTick=ticks;
        firstFrame=frames;
        started=now;
        quietSample=true;
        milestone("quiet_begin",true,"stationary after three seconds of warmup");
        return true;
    }
    if(!quietSample) return false;
    if(now-started<30000000) return true;
    quietSample=false;
    char info[104];
    std::snprintf(info,sizeof info,"frames=%u ticks=%u ms=%llu",frames-firstFrame,ticks-firstTick,
                  (unsigned long long)((now-started)/1000));
    milestone("quiet_end",ticks>firstTick && frames>firstFrame,info);
    captureNext("quiet");
    return false;
}
#endif
bool pump(){
    if(sysUtilCheckCallback()!=0) quit=true;
#ifdef BARONY_PS3_DEBUG_PROFILE
    if(!scripted())
#endif
    pad::pump();
    return !quit && !failed;
}
bool present(){
    pump();
#ifdef BARONY_RUN
    const bool saveMenu=menu;
    const bool captureFrame=saveMenu || captureStage;
    bool captured=!saveMenu || gpu::capture("/app_home/menu.ppm");
    if(captureStage) {
#ifdef BARONY_PS3_DEBUG_PROFILE
        // A synchronous /app_home write takes longer than the LAN peer's
        // disconnect timer. Snapshot this frame and write it after play.
        if(!std::strcmp(captureStage,"lan_floor")) {
            if(deferredLan || !gpu::captureDeferred()) milestone("capture",false,captureStage);
            else deferredLan=true;
        } else
#endif
        {
            char file[96];
            std::snprintf(file,sizeof file,"/app_home/%s.ppm",captureStage);
            milestone("capture",gpu::capture(file),captureStage);
        }
        captureStage=nullptr;
    }
#endif
#ifdef BARONY_PS3_DEVTOOL
    if(initialized && !loading) dev::beforePresent();
#endif
    const bool ok=gpu::present();
#ifdef BARONY_PS3_DEVTOOL
    if (ok) dev::frame();
#endif
#ifdef BARONY_RUN
    if(ok) {
        using metrics::Phase;
        render::profileFrame(ticks,intro);
        static bool wasLoading=true;
        const bool inLoad=!initialized || loading;
        metrics::frame(captureFrame ? Phase::Capture : (inLoad || wasLoading) ? Phase::Loading :
            intro ? Phase::Menu : gamePaused ? Phase::Paused :
            quietSample ? Phase::Quiet : Phase::Active, ticks);
        wasLoading=inLoad;
    }
#endif
    if(ok) ui::endFrame();
    if(!frames || !ok) milestone("presented",ok);
    ++frames;
#ifdef BARONY_RUN
    if(saveMenu) {
        menu=false;
        memory("menuMemory");
        milestone("menu",captured && ok && gpu::stats().draws>0,"Play Game enabled");
        quit=true;
    }
    if(!(frames%300)) memory("progress");
#endif
    if(!ok) failed=true;
    return ok && !quit;
}
bool menuReady(){
#ifdef BARONY_RUN
    menu=true;
#endif
    return !quit;
}
static content::File readData(const char* name) {
    const auto path=std::string(BASE_DATA_DIR)+name;
    return content::File(std::fopen(path.c_str(),"rb"));
}
#if defined(BARONY_DEBUG_HDD) || defined(NDEBUG)
static bool prepareGameModule() {
    // SYSUTIL_GAME is separate from the base SYSUTIL module. The pinned
    // PSL1GHT sysModuleId enum lacks the game content utility entry.
    constexpr auto gameModule=static_cast<sysModuleId>(0x003e);
    if(sysModuleIsLoaded(gameModule)==0) return true;
    const auto result=sysModuleLoad(gameModule);
    return result==0 || unsigned(result)==SYSMODULE_ERR_DUPLICATE;
}
#endif
#if defined(BARONY_DEBUG_HDD)
static bool permitDevelopmentRoot() {
    if(!prepareGameModule()) { tty("HDD could not load SYSUTIL_GAME\n"); return false; }
    tty("HDD SYSUTIL_GAME ready\n");
    return content::permitGameData(!std::strcmp(testName(),"hddinit"));
}
#endif
#ifdef NDEBUG
static bool titleAllowed=false;
static content::File openInput(const std::string& path) {
    return content::File(std::fopen(path.c_str(),"rb"));
}
static void selectDataRoot() {
    // Never follow an arbitrary path returned by the host. The only title
    // fallback is the content directory of this installed application.
    u32 type=0,attrs=0;
    sysGameContentSize size{};
    char name[128]{},base[256]{},usrdir[256]{};
    const bool loaded=prepareGameModule();
    titleAllowed=loaded && sysGameBootCheck(&type,&attrs,&size,name)==0 &&
        sysGameContentPermit(base,usrdir)==0 &&
        !std::strcmp(base,"/dev_hdd0/game/BNYPS3001") &&
        !std::strcmp(usrdir,"/dev_hdd0/game/BNYPS3001/USRDIR");
    content::standaloneRoot=content::selectRoot(titleAllowed,[loaded] {
        return loaded && content::permitGameData() ? content::dataRoot : nullptr;
    },openInput);
}
#endif
#if defined(BARONY_DEBUG_HDD) && defined(BARONY_VALIDATOR)
static void checkReadAccess(const char* name,const char* path) {
    sysFSStat stat{};
    const auto result=sysLv2FsStat(path,&stat);
    s32 fd=-1;
    const auto opened=sysLv2FsOpen(path,O_RDONLY,&fd,0,nullptr,0);
    if(opened==0) sysLv2FsClose(fd);
    std::printf("Data access %s stat=%08x mode=%o uid=%u gid=%u size=%llu open=%08x\n",
        name,unsigned(result),unsigned(stat.st_mode),unsigned(stat.st_uid),unsigned(stat.st_gid),
        (unsigned long long)stat.st_size,unsigned(opened));
}
#endif
static const char* levelListError="CANNOT ACCESS GAME DATA";
static bool dataCheck() {
    errno=0;
    auto* f=readData("maps/levels.txt").release();
    if(!f) {
        levelListError=errno==EACCES?"READ DENIED   CHECK GAME DATA PERMISSIONS":
            (errno==ENOENT?"MISSING MAPS/LEVELS.TXT":"CANNOT OPEN MAPS/LEVELS.TXT");
        return false;
    }
    const bool result=std::fgetc(f)!=EOF;
    if(std::fclose(f)==0 && result) return true;
    levelListError="CANNOT READ MAPS/LEVELS.TXT";
    return false;
}
constexpr char fingerprint[]="8fc5a10016394304e07e7aac1f54c5fccc161e6f9a59c4788c1776fcfa3808fc";
static bool dataScreen(const char* line,const char* detail) {
    const int scale=gpu::width()>=1280?3:2;
    return gpu::clear({},0xff101824,true,true)
        && gpu::overlay(48,56,scale,line)
        && gpu::overlay(48,108,scale,BASE_DATA_DIR)
        && gpu::overlay(48,158,scale,detail)
        && gpu::present();
}
static bool verifyProgress(void* user,const content::Result& progress) {
    auto& last=*static_cast<u64*>(user);
    const u64 now=sysGetSystemTime();
    if(now-last<125000) return !quit;
    last=now;
    if(sysUtilCheckCallback()!=0 || quit) return false;
    char line[72];
    std::snprintf(line,sizeof line,"%u / 13872 FILES   %u MIB",unsigned(progress.files),
                  unsigned(progress.bytes>>20));
#ifdef BARONY_RUN
    static u64 nextUpdate=0;
    if(now>=nextUpdate) {
        char msg[112];
        std::snprintf(msg,sizeof msg,"BNY_VERIFY %s\n",line);
        tty(msg);
        nextUpdate=now+10000000;
    }
#endif
    return dataScreen("BARONY   VERIFYING GAME DATA",line);
}
static bool prepareContent(bool validate,content::Result& result) {
    content::Root root;
    if(!root.configure(BASE_DATA_DIR,result.error)) return false;
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(BARONY_DEBUG_HDD)
    content::File manifest(std::fopen("/app_home/Barony.manifest","rb"));
#elif defined(NDEBUG)
    auto manifest=content::openIndex(titleAllowed,BASE_DATA_DIR,openInput);
    if(!manifest) { result.error="REINSTALL THE BARONY PKG"; return false; }
    if(const auto* name=content::missingInput(BASE_DATA_DIR,openInput)) {
        result.error=std::string("CHECK COPY   ")+name;
        return false;
    }
#else
    auto manifest=readData("Barony.manifest");
#endif
    if(!manifest) { result.error="Missing Barony.manifest"; return false; }
    if(!content::loadIndex(root,manifest.get(),fingerprint,result)) return false;
    char info[152];
    std::snprintf(info,sizeof info,"files=%u sha256=%s",unsigned(result.files),result.fingerprint.c_str());
    milestone("index",result.files==13872 && result.fingerprint==fingerprint,info);
    if(!validate) return !failed;
    if(std::fseek(manifest.get(),0,SEEK_SET)) {result.error="Cannot rewind manifest"; return false;}
    u64 last=0;
    if(!content::verify(root,manifest.get(),fingerprint,result,verifyProgress,&last)) return false;
    std::snprintf(info,sizeof info,"files=%u bytes=%llu sha256=%s",unsigned(result.files),
                  (unsigned long long)result.bytes,result.fingerprint.c_str());
    milestone("verified",result.files==13872 && result.bytes==797552597 && result.fingerprint==fingerprint,info);
    return !failed;
}
static bool roundtrip(){
#ifdef BARONY_RUN
    char data[sizeof(RUN_ID)]{};
    auto* src=std::fopen("/app_home/input.txt","rb");
    if(!src) return false;
    size_t n=std::fread(data,1,sizeof data,src);
    if(std::fclose(src) || n!=sizeof(RUN_ID)-1 || std::strcmp(data,RUN_ID)) return false;
    auto* dst=std::fopen("/app_home/result.txt","wb");
    if(!dst) return false;
    bool ok=std::fwrite(data,1,n,dst)==n;
    return std::fclose(dst)==0 && ok;
#else
    return true;
#endif
}
static bool deathCamera = false;
void setDeathCamera(bool active) { deathCamera = active; }
#if defined(NDEBUG) || defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_NATIVE_GAME)
#ifdef BARONY_PS3_STORAGE_PROBE
static unsigned readFrames=0,writeFrames=0;
#endif
static void profileWait(bool writing) {
    if(quit || failed || !gpu::betweenFrames()) return;
#ifdef BARONY_NATIVE_GAME
    if (!std::strcmp(testName(), "nativedeath")) {
        char line[112];
        std::snprintf(line, sizeof line, "BNY_WAIT frame=%u tick=%u write=%d\n",
                      frames, unsigned(ticks), int(writing));
        tty(line);
    }
#endif
    // Keep the cause of death and grave visible, even if another service
    // checks the slot. Still record unexpected waits in diagnostics above.
    if (deathCamera) return;
    // Nothing here may re-enter the game's asset or profile readers. Both
    // labels use the same opaque footprint so old spinner pixels are erased.
    const int scale=gpu::height()>=960?4:gpu::height()>=720?3:2;
    const int x=gpu::width()-86*scale, y=gpu::height()-36*scale;
    gpu::State cell{};
    cell.scissorEnabled=true;
    const auto box = [&](int left, int top, int w, int h, u32 color) {
        cell.scissor={x+left*scale,y+top*scale,w*scale,h*scale};
        return gpu::clear(cell,color,true,false);
    };
    bool ok=gpu::repeatFrame()
        && box(0,0,70,22,0xff160f18)
        && box(1,1,68,20,0xffb08a59)
        && box(2,2,66,18,0xff3e2935)
        && box(2,3,66,17,0xff231923)
        && gpu::overlay(x+(writing?24:21)*scale,y+7*scale,scale,
                        writing?"Saving":"Loading",0xffffe6ae);
    static constexpr int ring[8][2]={{0,-5},{4,-4},{5,0},{4,4},{0,5},{-4,4},{-5,0},{-4,-4}};
    static constexpr u32 gold[8]={0xffffebae,0xfff9c36c,0xffd89b51,0xffaf7340,
                                   0xff875136,0xff693e33,0xff553232,0xff4b2c2f};
    const unsigned beat=unsigned(sysGetSystemTime()/125000)%8;
    for(int i=0;ok && i<8;++i) {
        ok=box(10+ring[i][0],10+ring[i][1],2,2,gold[(beat+8-i)%8]);
    }
#ifdef BARONY_NATIVE_GAME
    if (ok && !deferredToast && initialized && !intro && !std::strcmp(testName(),"nativedeath"))
        deferredToast=gpu::captureDeferred();
#endif
    if(!ok || !gpu::present()) milestone("profileFrame",false);
#ifdef BARONY_PS3_STORAGE_PROBE
    else if(writing) ++writeFrames;
    else ++readFrames;
#endif
}
#endif
int run(int argc,char** argv) {
    milestone("startup");
    std::atexit(finish);
    std::set_new_handler([]{memory("allocationFailure"); std::set_new_handler(nullptr);});
    memory("memory");
    milestone("file",roundtrip());
    if(sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0,systemEvent,nullptr)!=0) {
        milestone("callback",false);
        return 1;
    }
    const bool video=gpu::init();
    milestone("video",video);
#ifdef BARONY_RUN
    if(video && !metrics::start(RUN_ID,BUILD_ID,SCENARIO,TEST_SEED,ticks,tty,"hdr=off"))
        milestone("metrics",false);
#endif
    int code=1;
    if(video && !failed) {
#if defined(NDEBUG) || defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_NATIVE_GAME)
        storage::setWaitPump(profileWait);
#endif
#ifdef BARONY_PS3_STORAGE_PROBE
        // The GPU's initial clear is an open frame. Complete it before
        // the probe invokes the same between-frame pump as the game.
        if(!gpu::present()) milestone("profileInitialFrame",false);
        else code=barony::storage::probe(testName(),milestone)?0:1;
        char status[96];
        std::snprintf(status,sizeof status,"BNY_SAVE presented read=%u write=%u\n",readFrames,writeFrames);
        tty(status);
#else
#ifdef NDEBUG
        selectDataRoot();
#endif
#if defined(BARONY_DEBUG_HDD)
        const bool probe=!std::strcmp(testName(),"hddcheck") || !std::strcmp(testName(),"hddinit");
        const bool access=permitDevelopmentRoot();
#ifdef BARONY_VALIDATOR
        if(access && !probe) {
            checkReadAccess("owner",content::ownerPath);
            checkReadAccess("manifest",BASE_DATA_DIR "Barony.manifest");
            checkReadAccess("levels",BASE_DATA_DIR "maps/levels.txt");
        }
#endif
        const bool found=access && (probe || dataCheck());
#else
        const bool found=dataCheck();
#endif
        milestone("dataRoot",found,BASE_DATA_DIR);
#if defined(BARONY_DEBUG_HDD)
        if(probe) {
            // Only test authorization here. Full validation still requires all files.
            milestone("marker",access);
            code=access?0:1;
        } else
#endif
        {
        if(!dataScreen("BARONY   LOADING","CHECKING GAME DATA")) milestone("bootFrame",false);
#ifdef BARONY_PS3_DEBUG_PROFILE
        const bool validationOnly=!std::strcmp(testName(),"validate");
        const bool verify=validationOnly;
#else
        const bool validationOnly=false;
        const bool verify=bool(readData("Barony.verify"));
#endif
        content::Result result;
        if(found && !failed && prepareContent(verify,result)) {
#ifndef BARONY_VALIDATOR
            if (!validationOnly) {
                const bool online = spu::start();
                log(online ? "BNY_SPU online=1\n" : "BNY_SPU online=0\n");
            }
#endif
#ifdef BARONY_VALIDATOR
            code=validationOnly?0:1;
#elif defined(BARONY_NATIVE_GAME)
            if (storage::nativeGame(false, testName(), RUN_ID, TEST_SEED, milestone)) {
                code=baronyGame(argc,argv);
                // No writer may overlap the independent cold shutdown check.
                if (storage::drainTitleWrites() != storage::Result::ok ||
                    !storage::nativeGame(true, testName(), RUN_ID, TEST_SEED, milestone)) code=1;
            }
#else
            code=validationOnly?0:baronyGame(argc,argv);
#endif
        } else {
            char reason[128];
            std::snprintf(reason,sizeof reason,"%.120s",found?result.error.c_str():levelListError);
            for(char* c=reason;*c;++c) if(*c=='"' || *c=='\\' || *c<' ') *c='?';
            milestone("contentError",false,reason);
            reason[(gpu::width()>=1280)?64:46]=0;
            dataScreen(found?"BARONY   CHECK GAME DATA":"COPY STEAM GAME DATA TO",reason);
            for(int i=0;i<600 && !quit;++i){sysUtilCheckCallback();sysUsleep(16667);}
        }
#ifdef BARONY_PS3_DEVTOOL
        dev::stop();
#endif
        content::resetIndex();
        }
#endif
#if defined(NDEBUG) || defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_NATIVE_GAME)
        storage::setWaitPump(nullptr);
#endif
    }
#ifndef BARONY_VALIDATOR
    spu::stop();
#endif
    metrics::finish();
#if defined(BARONY_RUN) && defined(BARONY_PS3_DEBUG_PROFILE)
    if(deferredLan) milestone("capture",gpu::saveDeferred("/app_home/lan_floor.ppm"),"lan_floor");
#ifdef BARONY_NATIVE_GAME
    if(deferredToast) tty(gpu::saveDeferred("/app_home/profile-toast.ppm") ?
                          "BNY_TOAST captured\n" : "BNY_TOAST capture failed\n");
#endif
#endif
    if(video) {
#ifndef BARONY_VALIDATOR
        render::destroy();
#endif
        gpu::shutdown();
    }
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    done=true;
    milestone("shutdown",code==0 && !failed);
#ifdef BARONY_RUN
    tty("BNY_END_" RUN_ID "\n");
#endif
    return failed?1:code;
}
}
int main(int argc,char** argv){return barony::platform::run(argc,argv);}
#ifdef BARONY_PS3_DEBUG_PROFILE
namespace HostScenario {
bool holdQuiet(){return barony::platform::holdQuietScene();}
}
#endif
