#include "bridge.hpp"
#include "game_adapter.hpp"
#include "protocol.hpp"
#include "../gpu/gpu.hpp"
#include "../spu/timing.hpp"
#include <cstdlib>
#include <cstdio>
#include <sys/systime.h>
#include <sys/thread.h>
extern "C" {
#include "../net/barony_sockets.h"
}

namespace barony::dev {
namespace {
constexpr unsigned consolePort=57168, hostPort=57169, shotPort=57172;
constexpr uint64_t second=1000000;
struct Sample {
    GameStats game;
    unsigned frame, rate10, meanUs, worstUs;
    spu::Window timing;
    unsigned elapsed, intervals;
};
struct Line { char text[288]; };
struct Reply { unsigned id; bool ok; char text[240]; };
Ring<Sample,4> samples;
Ring<Command,8> requests;
Ring<Reply,16> replies;
Ring<Line,128> logs;
std::atomic_flag logWriter=ATOMIC_FLAG_INIT;
std::atomic<unsigned> running{0}, subscribed{0}, drops{0};
sys_ppu_thread_t thread;

// Only the worker allocates, frees or transmits a screenshot. The game
// thread owns these pixels strictly between Requested and Ready/Failed.
enum class Stage : unsigned { Idle, Requested, Capturing, Ready, Failed };
struct Screenshot {
    static constexpr unsigned capacity=1920*1080*3, chunk=1200;
    std::atomic<Stage> stage{Stage::Idle};
    unsigned char* pixels=nullptr;
    unsigned width=0, height=0;
    unsigned id=0;
    uint64_t expires=0;
    bool sentLast=false;
    bool release() {
        auto current=stage.load();
        if (current==Stage::Capturing || !stage.compare_exchange_strong(current,Stage::Idle))
            return false;
        std::free(pixels);
        pixels=nullptr;
        return true;
    }
} shot;

sockaddr_in address(unsigned ip,unsigned port) {
    // The PPU and network use the same byte order.
    sockaddr_in addr{};
    addr.sin_len=sizeof addr;
    addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=ip;
    addr.sin_port=port;
    return addr;
}

int openSocket() {
    const int fd=barony_socket(SOCK_DGRAM);
    if (fd<0) return -1;
    const auto local=address(BARONY_LOCAL_IP,consolePort);
    if (barony_nonblocking(fd,1)<0 ||
        bind(fd,reinterpret_cast<const sockaddr*>(&local),sizeof local)<0) {
        closesocket(fd);
        return -1;
    }
    return fd;
}

// Only the worker touches the socket, serializes messages or checks peers.
// No listener or a failed send never blocks the next frame.
struct Peer {
    int fd=-1;
    const sockaddr_in host=address(BARONY_PEER_IP,hostPort);
    uint64_t expires=0, nextCommand=0;
    unsigned seq=0, seen[64]{}, cursor=0;
    char session[17]{};
    char packet[1300];

    template<class... Args> void send(const char* type,const char* fmt,Args... args) {
        const int head=std::snprintf(packet,sizeof packet,
            "{\"v\":1,\"type\":\"%s\",\"session\":\"%s\",\"seq\":%u,",type,session,++seq);
        if (head<=0 || head>=int(sizeof packet)) { ++drops; return; }
        const int n=std::snprintf(packet+head,sizeof packet-head,fmt,args...);
        if (n<=0 || n>=int(sizeof packet)-head ||
            barony_sendto(fd,packet,head+n,MSG_DONTWAIT,reinterpret_cast<const sockaddr*>(&host),sizeof host)!=head+n)
            ++drops;
    }
    void reply(unsigned id,bool ok,const char* text) {
        char value[512];
        escape(value,text);
        send("reply","\"id\":%u,\"ok\":%s,\"text\":\"%s\"}",id,ok?"true":"false",value);
    }
    void stats(const Sample& s) {
        const auto& g=s.game;
        char name[192],region[80],state[48],spu[16]="null";
        escape(name,g.map); escape(region,g.region); escape(state,g.state);
        if (g.spu_jobs!=UINT32_MAX) std::snprintf(spu,sizeof spu,"%u",g.spu_jobs);
#ifdef BARONY_PS3_DEBUG_PROFILE
        constexpr auto build="development";
#else
        constexpr auto build="standalone";
#endif
        char pools[320]{};
        const auto& p = g.pools;
        if (p.valid) {
            const int size = std::snprintf(pools, sizeof pools,
                ",\"pools\":{\"images\":%u,\"text\":%u,\"names\":%u,\"voxels\":%u,"
                "\"entities\":%u,\"stats\":%u,\"map\":%u,\"spells\":%u,"
                "\"audio\":%u,\"saves\":%u,\"rimages\":%u,\"rtext\":%u}",
                p.images,p.text,p.names,p.voxels,p.entities,p.stats,p.map,p.spells,
                p.audio,p.saves,p.rimages,p.rtext);
            if (size <= 0 || size >= int(sizeof pools)) pools[0] = 0;
        }
        char timing[192]{};
        const auto& t = s.timing;
        if (t.valid && s.elapsed) {
            const int size = std::snprintf(timing, sizeof timing,
                ",\"spu\":{\"us\":%u,\"frames\":%u,\"view\":%u,\"roof\":%u,"
                "\"voxel\":%u,\"wait\":%u,\"peak\":%u,\"jobs\":%u,\"missed\":%u}",
                s.elapsed,s.intervals,t.viewUs,t.roofUs,t.voxelUs,t.waitUs,t.peakUs,t.jobs,t.missed);
            if (size <= 0 || size >= int(sizeof timing)) timing[0] = 0;
        }
        send("stats","\"build\":\"%s\",\"state\":\"%s\",\"map\":\"%s\",\"region\":\"%s\","
             "\"level\":%d,\"seed\":%u,\"ticks\":%u,\"frame\":%u,\"fps\":%u.%u,"
             "\"ms\":%u.%03u,\"max_ms\":%u.%03u,\"drops\":%u,"
             "\"xdr_free\":%u,\"xdr_total\":%u,\"spu_jobs\":%s,"
             "\"hp\":%d,\"max_hp\":%d,\"mp\":%d,\"max_mp\":%d,\"secret\":%u,\"cheats\":%u,"
             "\"cheats_control\":%u,\"screenshot\":true,\"xmb\":true,\"draws\":%u,\"triangles\":%u,\"uploads\":%u,\"waits\":%u,\"wait_us\":%llu,"
             "\"textures\":%u,\"rsx_used\":%u,\"rsx_total\":%u%s%s}",
             build,state,name,region,g.level,g.seed,g.ticks,s.frame,s.rate10/10,s.rate10%10,
             s.meanUs/1000,s.meanUs%1000,s.worstUs/1000,s.worstUs%1000,drops.load(),
             g.xdr_free,g.xdr_total,spu,g.hp,g.max_hp,g.mp,g.max_mp,g.secret,g.cheats,
             unsigned(g.cheats_control),g.draws,g.triangles,g.uploads,g.waits,g.wait_us,
             g.textures,g.rsx_used,g.rsx_total,pools,timing);
    }
    // Network-order integers are native on the big-endian PPU. One
    // selective retry window per pass bounds the cost of a busy client.
    void screenshot(const char* data,uint64_t now) {
        if (std::memcmp(data,"BPS1",4) || std::memcmp(data+4,session,16)) return;
        uint32_t fields[3];
        std::memcpy(fields,data+20,sizeof fields);
        const unsigned id=fields[0], base=fields[1], mask=fields[2];
        if (!id || (base&15) || base>=Screenshot::capacity/Screenshot::chunk ||
            !mask || mask>65535) return;
        const auto endpoint=address(BARONY_PEER_IP,shotPort);
        auto write=[&](unsigned count) {
            return barony_sendto(fd,packet,count,MSG_DONTWAIT,
                reinterpret_cast<const sockaddr*>(&endpoint),sizeof endpoint)==int(count);
        };
        auto error=[&](unsigned code) {
            std::memcpy(packet,"BPE1",4);
            std::memcpy(packet+4,&id,4);
            std::memcpy(packet+8,&code,4);
            write(12);
        };
        if (id!=shot.id) {
            if (base) return error(3);
            if (shot.pixels && !shot.sentLast) return error(1);
            if (!shot.release()) return error(1);
            shot.pixels=static_cast<unsigned char*>(std::malloc(Screenshot::capacity));
            if (!shot.pixels) return error(2);
            shot.id=id;
            shot.sentLast=false;
            shot.expires=now+4*second;
            shot.stage.store(Stage::Requested);
            return;
        }
        const auto stage=shot.stage.load();
        if (stage==Stage::Idle) return error(3);
        if (stage==Stage::Failed) { shot.release(); return error(2); }
        if (stage!=Stage::Ready) return;
        shot.expires=now+2*second;
        const unsigned size=shot.width*shot.height*3;
        const uint16_t dims[]={uint16_t(shot.width),uint16_t(shot.height)};
        std::memcpy(packet,"BPF1",4);
        std::memcpy(packet+4,&id,4);
        std::memcpy(packet+12,dims,4);
        for (unsigned i=0;i<16;++i) {
            if (!(mask&(1u<<i))) continue;
            const unsigned index=base+i, offset=index*Screenshot::chunk;
            if (offset>=size) break;
            const unsigned count=size-offset<Screenshot::chunk ? size-offset : Screenshot::chunk;
            std::memcpy(packet+8,&index,4);
            std::memcpy(packet+16,shot.pixels+offset,count);
            if (!write(16+count)) break;
            if (offset+count==size) shot.sentLast=true;
        }
    }
    void receive(uint64_t now) {
        bool served=false;
        for (unsigned i=0;i<8;++i) {
            sockaddr_in src{};
            char data[160];
            const auto n=barony_receive_udp(fd,data,sizeof data,&src);
            if (n<0) break;
            if (src.sin_port==shotPort && n==32 && now<expires && !served) {
                screenshot(data,now);
                served=true;
                continue;
            }
            if (src.sin_port!=hostPort) continue;
            if (n==7 && !std::memcmp(data,"HELLO 1",7)) {
                expires=now+3*second;
                subscribed.store(1);
                continue;
            }
            Command c;
            if (now>=expires || !parseCommand(data,unsigned(n),session,c)) continue;
            bool duplicate=false;
            for (auto id:seen) if (id==c.id) duplicate=true;
            if (duplicate) continue;
            seen[cursor++%64]=c.id;
            c.received=now;
            if (now<nextCommand || !requests.push(c)) reply(c.id,false,"Busy. Try again shortly.");
            else nextCommand=now+100000;
        }
    }
    void transmit(bool active) {
        Reply r;
        for (unsigned i=0;i<4 && replies.pop(r);++i) if (active) reply(r.id,r.ok,r.text);
        Sample sample;
        if (samples.pop(sample) && active) stats(sample);
        Line line;
        for (unsigned i=0;i<6 && logs.pop(line);++i) {
            if (!active) continue;
            char value[600];
            escape(value,line.text);
            send("log","\"text\":\"%s\"}",value);
        }
    }
};

void worker(void*) {
    Peer peer;
    std::snprintf(peer.session,sizeof peer.session,"%016llx",(unsigned long long)sysGetSystemTime());
    uint64_t retry=0;
    while (running.load()) {
        const auto now=sysGetSystemTime();
        if (shot.pixels && now>=shot.expires) shot.release();
        if (peer.fd<0 && now>=retry) {
            peer.fd=openSocket();
            retry=now+2*second;
        }
        if (peer.fd>=0) peer.receive(now);
        const bool active=now<peer.expires;
        if (!active) subscribed.store(0);
        peer.transmit(active);
        sysUsleep(active ? 10000 : 40000);
    }
    if (peer.fd>=0) {
        // A command can end the last frame before the next worker pass.
        Reply r;
        while (replies.pop(r)) peer.reply(r.id,r.ok,r.text);
        closesocket(peer.fd);
    }
    sysThreadExit(0);
}
}

void start() {
    // Initialize the shared library once during boot before any game socket.
    if (running.load() || barony_net_start()<0) return;
    char name[]="Barony Monitor";
    running.store(1);
    if (sysThreadCreate(&thread,worker,nullptr,1500,128*1024,THREAD_JOINABLE,name)) running.store(0);
}
void stop() {
    if (!running.exchange(0)) return;
#ifdef BARONY_PS3_DEBUG_PROFILE
    reportPoolTimes();
#endif
    uint64_t result=0;
    sysThreadJoin(thread,&result);
    shot.release();
    subscribed.store(0);
}
void beforePresent() {
    if (shot.stage.load(std::memory_order_relaxed)!=Stage::Requested) return;
    auto requested=Stage::Requested;
    if (!shot.stage.compare_exchange_strong(requested,Stage::Capturing)) return;
    const bool ok=gpu::captureRgb(shot.pixels,Screenshot::capacity,shot.width,shot.height);
    shot.stage.store(ok ? Stage::Ready : Stage::Failed);
}
void frame() {
    static unsigned frameCount=0, intervals=0, worst=0;
    static uint64_t start=0, previous=0;
    ++frameCount;
    if (!subscribed.load()) { start=0; return; }
    const auto now=sysGetSystemTime();
    if (!start) {
        previous=start=now;
        worst=intervals=0;
        spu::takeWindow(); // Discard activity before the current subscription.
        return;
    }
    const uint64_t elapsed=now-start;
    if (now-previous>worst) worst=unsigned(now-previous);
    previous=now;
    ++intervals;
    if (elapsed<second/2) return;
    Sample s{};
    s.frame=frameCount;
    s.rate10=unsigned((intervals*10*second+elapsed/2)/elapsed);
    s.meanUs=unsigned(elapsed/intervals);
    s.worstUs=worst;
    s.timing=spu::takeWindow();
    s.elapsed=elapsed <= UINT32_MAX ? unsigned(elapsed) : 0;
    s.intervals=intervals;
    sample(s.game);
    if (!samples.push(s)) ++drops;
    start=now;
    intervals=worst=0;
}
void dispatch() {
    Command cmd;
    if (!requests.pop(cmd) || !subscribed.load()) return;
    Reply answer{};
    answer.id=cmd.id;
    if (sysGetSystemTime()-cmd.received>second)
        std::strcpy(answer.text,"Expired during loading. Try again when ready.");
    else answer.ok=execute(cmd.text,answer.text,sizeof answer.text);
    if (!replies.push(answer)) ++drops;
}
void logLine(const char* message) {
    if (!subscribed.load(std::memory_order_relaxed) || !message || !*message) return;
    if (logWriter.test_and_set(std::memory_order_acquire)) { ++drops; return; }
    Line line{};
    unsigned n=0;
    for (; n+1<sizeof line.text && message[n];++n) line.text[n]=message[n];
    while (n && (line.text[n-1]=='\r' || line.text[n-1]=='\n')) line.text[--n]=0;
    if (n && !logs.push(line)) ++drops;
    logWriter.clear(std::memory_order_release);
}
}
