#include "draw_backend.hpp"
#include "render.hpp"
#include "voxel_draw.hpp"
#include "tiles/atlas.hpp"
#include "src/engine/voxel_mesh.hpp"
#include "world_corners.hpp"
#include "world_cover.hpp"
#if defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)
#include "world_batch.hpp"
#endif
#include "metrics/render_cost.hpp"
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "game.hpp"
#include "gpu/commands.hpp"
#include <cstdio>
#ifdef __PPU__
#include "debug_marker.hpp"
#include "gpu/flip.hpp"
#include <sys/systime.h>
#else
#include <chrono>
#endif
#endif

namespace barony::render {
namespace {
using Vec=std::array<float,4>;
struct Vertex : gpu::Vertex { gpu::Bias bias{}; };
picking::Sample* pick=nullptr;
#ifdef BARONY_PS3_DEBUG_PROFILE
struct PassCost {
    unsigned calls,vertices;
    uint64_t duration;
    unsigned us() const {
#ifdef __PPU__
        static const auto frequency=sysGetTimebaseFrequency();
        return unsigned(duration*1000000ull/frequency);
#else
        return unsigned(duration);
#endif
    }
};
struct QueryCost {
    PassCost before;
    uint64_t start;
    unsigned rejected;
} query{};
struct FrameCost {
    PassCost world,voxel,sprite,ui,selection;
    unsigned culledCalls,culledVertices;
    unsigned peakModel,peakVertices,camera[3],peakLight,factor;
} cost{};
uint64_t timeUs() {
#ifdef __PPU__
    return sysGetSystemTime();
#else
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
// Accumulate raw time-base ticks per pass and convert only when emitting
// a sample. Hundreds of individual calls to the system clock per frame
// otherwise add work to the path being measured.
uint64_t drawClock() {
#ifdef __PPU__
    return __builtin_ppc_get_timebase();
#else
    return timeUs();
#endif
}
struct DrawCost {
    PassCost& pass;
    unsigned count;
    uint64_t start;
    DrawCost(Pipeline k,unsigned n)
        :pass(pick ? cost.selection : k==Pipeline::World ? cost.world :
              k==Pipeline::Voxel ? cost.voxel : k==Pipeline::Sprite ? cost.sprite : cost.ui),
         count(n),start(drawClock()){}
    ~DrawCost() {
        pass.duration+=drawClock()-start;
        if(!count) return; // include culling cost, count only submitted geometry
        ++pass.calls;
        pass.vertices+=count;
        if(&pass==&cost.voxel && count>cost.peakVertices && voxels::isModelVao(ctx.array)) {
            cost.peakVertices=count;
            cost.peakModel=ctx.array & 0xffffffu;
        }
    }
};
#endif

Vec mul(const Values& m,const Vec& v) {
    Vec out;
    for(int i=0;i<4;i++) out[i]=m[i]*v[0]+m[4+i]*v[1]+m[8+i]*v[2]+m[12+i]*v[3];
    return out;
}
Vec value(const Values& a){return {a[0],a[1],a[2],a[3]};}

// Adjacent chunks and the depth pass share tile corners. Only exact
// X/Y/Z references are safe to reuse across draws, and only while every
// bit of both matrices is unchanged. UVs stay draw-local.
struct WorldClips {
    static constexpr unsigned slots=512;
    Values view,proj;
    uint16_t tags[slots];
    Vec clips[slots];
    void begin(const Values* u) {
        if(std::memcmp(&view,&u[View],sizeof view) || std::memcmp(&proj,&u[Proj],sizeof proj)) {
            view=u[View];
            proj=u[Proj];
            std::memset(tags,0,sizeof tags);
        }
    }
    Vec get(unsigned ref,const unsigned char* xyz) {
        const unsigned height=ref&corners::grid;
        const unsigned x=ref&(corners::gridSide-1);
        const unsigned z=(ref>>corners::gridBits)&(corners::gridSide-1);
        const unsigned slot=(2*(x+17*z)+(height==corners::upper))&(slots-1);
        const bool exact=height && height!=corners::grid;
        if(exact && tags[slot]==ref) {
#ifdef BARONY_TEST_WORLD_CHUNKS
            ++corners::clipHits;
#endif
            return clips[slot];
        }
        Vec pos;
        std::memcpy(pos.data(),xyz,12);
        pos[3]=1;
        const auto clip=mul(proj,mul(view,pos));
        if(exact) {
            tags[slot]=uint16_t(ref);
            clips[slot]=clip;
        }
        return clip;
    }
} worldClips{};

// Share only object-space bounds between rendering and picking. Evaluate
// camera, transforms, depth, dither and entity identity on every submission.
struct PickBox {
    Vec low,high;
    void transform(const Values& m) {
        Vec lo,hi;
        // Bound each matrix multiply in the same order as mul(). A rotated
        // box can grow at each step, but a covered point cannot escape it.
        for(unsigned row=0;row<4;++row) {
            float a=0,b=0;
            for(unsigned col=0;col<4;++col) {
                const float c=m[4*col+row];
                a+=c*(c<0?high[col]:low[col]);
                b+=c*(c<0?low[col]:high[col]);
            }
            lo[row]=a; hi[row]=b;
        }
        low=lo; high=hi;
    }
    static picking::Vertex clip(const Vec& v) { return {v[0],v[1],v[2],v[3]}; }
    bool outside(float epsilon) const {
        // Use the most permissive W for the whole box. Never divide by W,
        // including for a model that straddles the eye or a clip plane.
        for(unsigned i=0;i<4;++i)
            if(!std::isfinite(low[i]) || !std::isfinite(high[i])) return false;
        const float edge=high[3]+epsilon;
        for(unsigned i=0;i<3;++i)
            if(low[i]>edge || high[i]<-edge) return true;
        return false;
    }
    bool offscreen(const Values& mvp,const Values* u, const State* state=nullptr,unsigned inputs=0) const {
        auto box=*this;
        box.transform(mvp);
        // The RSX DP4 may round differently. Bound the sum of absolute
        // products, so large terms that cancel still get a safe margin.
        float scale=1;
        for(unsigned col=0;col<4;++col) {
            const auto* c=&mvp.v[col*4];
            const float weight=std::fabs(c[0])+std::fabs(c[1])+std::fabs(c[2])+std::fabs(c[3]);
            scale+=weight*std::max(std::fabs(low[col]),std::fabs(high[col]));
        }
        const float epsilon=1.e-5f*scale;
        if(!box.outside(epsilon)) {
            if(!state || !cover::world.size || inputs<3000 || !cover::world.eligible(*state))
                return false;
            const auto lowerZW=[](const Values& m,const PickBox& source) {
                float gap=0;
                for(unsigned col=0;col<4;++col) {
                    const float d=m[4*col+2]-m[4*col+3];
                    gap+=d*(d<0?source.high[col]:source.low[col]);
                }
                return gap;
            };
            if(!cover::world.obscured(box.low.data(),box.high.data(),lowerZW(mvp,*this),epsilon,0))
                return false;
            // The CPU fallback transforms each position in three steps.
            // Require a second, independently rounded bound for that path.
            box=*this;
            box.transform(u[Model]);
            box.transform(u[View]);
            const float gap=lowerZW(u[Proj],box);
            box.transform(u[Proj]);
            return cover::world.obscured(box.low.data(),box.high.data(),gap,epsilon,inputs);
        }
        // A fogged model or a missed allocation can take the streamed CPU
        // path. Require its differently ordered multiplies to agree as well.
        box=*this;
        box.transform(u[Model]);
        box.transform(u[View]);
        box.transform(u[Proj]);
        return box.outside(epsilon);
    }
};
PickBox bounds(voxels::View model) {
    struct Entry {
        unsigned vao,revision;
        int16_t lo[3],hi[3];
    };
    static Entry cache[512]{};
    auto& e=cache[ctx.array%512];
    const auto revision=voxels::store.revision();
    if(e.vao!=ctx.array || e.revision!=revision) {
        e.vao=ctx.array;
        e.revision=revision;
        // A cache collision or a new model used to scan every quad.
        // Reuse the same six outermost planes as face selection.
        const auto& g=models::faces::cached(ctx.array,revision,model);
        if(g.start[6]==model.count) g.bounds(e.lo,e.hi);
        else {
            for(unsigned j=0;j<3;++j) e.lo[j]=e.hi[j]=model.data[0].a[j];
            for(unsigned i=0;i<model.count;++i) {
                const auto& q=model.data[i];
                for(unsigned j=0;j<3;++j) {
                    e.lo[j]=std::min(e.lo[j],std::min(q.a[j],q.b[j]));
                    e.hi[j]=std::max(e.hi[j],std::max(q.a[j],q.b[j]));
                }
            }
        }
    }
    auto unpack=[](const int16_t *p)->Vec{return {.5f*p[0],.5f*p[1],.5f*p[2],1};};
    return {unpack(e.lo),unpack(e.hi)};
}

struct Stream {
    const unsigned char* bytes=nullptr;
    unsigned n=0;
    uint64_t version=0;
    Vec get(unsigned i,Vec v={0,0,0,1})const{
        if(n) std::memcpy(v.data(),bytes+i*n*sizeof(float),n*sizeof(float));
        return v;
    }
};
struct Source {
    voxels::View model{};
    Stream pos,uv,rgb;
    corners::Plan* plan=nullptr;
    bool init(const Program& p,unsigned limit) {
        if(voxels::isModelVao(ctx.array)) {
            model=voxels::lookup(ctx.array);
            return p.kind==Pipeline::Voxel && limit<=model.vertexCount();
        }
        const auto it=ctx.arrays.find(ctx.array);
        if(it==ctx.arrays.end()) return false;
        plan=&it->second.plan;
        Stream* streams[]={&pos,&uv,&rgb};
        for(int i=0;i<3;++i){
            int loc=p.attributes[i];
            if(loc<0) continue;
            const auto& attr=it->second.attrib[loc];
            if(!attr.enabled) continue;
            const auto buf=ctx.buffers.find(attr.buffer);
            if(buf==ctx.buffers.end()||!attr.components||
               limit>buf->second.bytes.size()/(sizeof(float)*attr.components)) return false;
            *streams[i]={buf->second.bytes.data(),unsigned(attr.components),buf->second.version};
        }
        return pos.n>0;
    }
};

Vec lighting(const Texture* t,const Vec& world,const Values& dims){
    if(!t||t->light.empty()||!dims[0]||!dims[1]) return {};
    const float x=std::clamp(world[0]*t->w/(32.f*dims[0])-.5f,0.f,float(t->w-1));
    const float y=std::clamp(world[2]*t->h/(32.f*dims[1])-.5f,0.f,float(t->h-1));
    int x0=int(x),y0=int(y),x1=std::min(x0+1,t->w-1),y1=std::min(y0+1,t->h-1);
    const float a=x-x0,b=y-y0;
    const float* top=t->light.data()+y0*t->w*4;
    const float* bottom=t->light.data()+y1*t->w*4;
    Vec v;
    for(int i=0;i<4;++i) v[i]=
        (1-b)*((1-a)*top[x0*4+i]+a*top[x1*4+i])+b*((1-a)*bottom[x0*4+i]+a*bottom[x1*4+i]);
    return v;
}

// Floors, walls and ceilings in adjacent chunks share X/Z lighting.
// Keep only the interpolated scale, before vertex RGB, Add and fog.
// Match both uniforms bit for bit and discard samples on texture edits.
struct GridLighting {
    static constexpr unsigned slots=512;
    const Texture* light;
    const Values* u;
    inline static Vec factor{},bias{};
    inline static uint16_t key[slots]{};
    inline static Vec samples[slots]{};
    GridLighting(const Texture* t,const Values* uniforms):light(t),u(uniforms) {
        if(!light || light->light.empty() || light->w!=u[MapDims][0] || light->h!=u[MapDims][1]) {
            light=nullptr;
            return;
        }
        if(corners::sampledLightmap!=light->light.data() ||
           std::memcmp(factor.data(),u[Factor].v,sizeof factor) ||
           std::memcmp(bias.data(),u[Light].v,sizeof bias)) {
            corners::sampledLightmap=light->light.data();
            factor=value(u[Factor]);
            bias=value(u[Light]);
            std::memset(key,0,sizeof key);
        }
    }
    const Vec* sample(unsigned ref) {
        if(!light || !(ref&corners::grid)) return nullptr;
        ref&=~corners::grid; // lightmap samples are independent of height
        const unsigned x=ref&(corners::gridSide-1);
        const unsigned z=(ref>>corners::gridBits)&(corners::gridSide-1);
        const unsigned slot=(x+17*z)&(slots-1);
        auto& color=samples[slot];
        const auto tag=uint16_t(ref+1); // zero is empty, including at (0,0)
        if(key[slot]!=tag) {
#ifdef BARONY_TEST_WORLD_CHUNKS
            ++corners::lightMisses;
#endif
            if(!x || !z || x>=unsigned(light->w) || z>=unsigned(light->h)) {
                // Preserve the original clamp and interpolation at map edges.
                // Cache that result across heights, just like the interior.
                const auto v=lighting(light,{32.f*x,0,32.f*z,1},u[MapDims]);
                for(unsigned i=0;i<4;++i) color[i]=factor[i]*(v[i]+bias[i]);
                key[slot]=tag;
                return &color;
            }
            // Interior grid points always land halfway between four
            // texels. Keep the original FP32 interpolation order and
            // preserve values brighter than the RGBA8 model lightmap.
            const auto* top=light->light.data()+((z-1)*light->w+x-1)*4;
            const auto* bottom=top+light->w*4;
            for(unsigned i=0;i<4;++i) {
                const float value=.5f*(.5f*top[i]+.5f*top[i+4])+.5f*(.5f*bottom[i]+.5f*bottom[i+4]);
                color[i]=factor[i]*(value+bias[i]);
            }
            key[slot]=tag;
        }
        return &color;
    }
};

#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
struct QuadStats { unsigned tries,retained,same,used,masked,skipped,relit,inside,outside; } quadStats{};
void recordMask(unsigned n,unsigned kept) {
    quadStats.masked+=n;
    quadStats.skipped+=n-kept;
    if(scene_check::request>=0 && !scene_check::reference) scene_check::worldResults+=n-kept;
}
#endif

#if (defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)) && !defined(BARONY_PS3_CPU_MODELS)
// The Labyrinth mesh numbers select cache slots, not assumed shapes. Prove
// the actual local geometry under this exact linear transform fits the
// worker envelope. Translation is checked separately on every draw.
bool fitsCell(unsigned type,voxels::View mesh,const Values& m) {
    struct Pose {
        unsigned revision,count;
        float linear[12];
        bool fits;
    };
    static Pose cache[6][4]{};
    const unsigned yaw=std::fabs(m[0])>.5f ? unsigned(m[0]<0) : 2u+unsigned(m[2]<0);
    auto& pose=cache[type][yaw];
    const auto revision=voxels::store.revision();
    if(pose.revision==revision && pose.count==mesh.count &&
       !std::memcmp(pose.linear,m.v,sizeof pose.linear)) return pose.fits;
    pose.count=mesh.count; pose.revision=revision;
    std::memcpy(pose.linear,m.v,sizeof pose.linear);
    pose.fits=false;
    if(m[3]!=0 || m[7]!=0 || m[11]!=0) return false;
    for(float a:pose.linear) if(!(std::fabs(a)<=2.f)) return false;
    auto box=bounds(mesh);
    for(unsigned k=0;k<3;++k)
        if(box.low[k]<-128 || box.high[k]>128) return false;
    auto local=m;
    local[12]=local[13]=local[14]=0;
    box.transform(local);
    for(unsigned k=0;k<3;++k) {
        const float radius=k==1 ? (type<2 ? 65.f : 33.f) : 17.f;
        if(!(box.low[k]>=-radius && box.high[k]<=radius)) return false;
    }
    return pose.fits=true;
}

#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
bool checkCell(unsigned code,voxels::View mesh,const Values* u) {
    // Verify one common separating plane for all corners under both the
    // combined hardware matrix and the streamed three-step CPU transform.
    const auto box=bounds(mesh);
    const auto mvp=models::product(u[Proj],models::product(u[View],u[Model]));
    unsigned planes=15;
    for(unsigned i=0;i<8;++i) {
        Vec point=box.low;
        for(unsigned k=0;k<3;++k) if(i&(1u<<k)) point[k]=box.high[k];
        for(auto clip:{mul(mvp,point),mul(u[Proj],mul(u[View],mul(u[Model],point)))}) {
            if(code==WORLD_IN) {
                for(unsigned k=0;k<3;++k) if(!(std::fabs(clip[k])<clip[3])) return false;
            } else {
                const float edge=clip[3]+.1f;
                planes&=(clip[0]>edge)|((clip[0]<-edge)<<1)|((clip[1]>edge)<<2)|((clip[1]<-edge)<<3);
            }
        }
    }
    return planes!=0;
}
#endif

unsigned sceneryCell(voxels::View mesh,const Values* u) {
    const unsigned type=(ctx.array&0xffffffu)-1215;
    if(type>=6 || scene_check::reference) return 0;
    const auto& m=u[Model];
    if(m[13]!=(type<2 ? -16.f : 47.f) || m[15]!=1) return 0;
    const unsigned code=world::batch.classify(m.v,u[View].v,u[Proj].v,type<2);
    if(!code || (code==WORLD_IN && cover::world.size) || !fitsCell(type,mesh,m)) return 0;
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
    static unsigned hits=0,checks=0,bad=0;
    ++hits;
    if(hits<=8 || hits%97==0 || scene_check::request>=0) {
        ++checks;
        if(!checkCell(code,mesh,u)) { ++bad; scene_check::failed=true; }
    }
    if(hits==1 || hits%4096==0 || bad) {
        char line[96];
        std::snprintf(line,sizeof line,"BNY_SCENERY hits=%u checked=%u bad=%u\n",hits,checks,bad);
        platform::log(line);
    }
    if(bad) return 0;
    if(scene_check::request>=0) ++scene_check::sceneryResults;
    if(code==WORLD_IN) ++quadStats.inside;
    else ++quadStats.outside;
#endif
    return code;
}
#endif

// A 4x4 world chunk samples at most 6x6 RGBA texels. If the view and
// those exact float bits have not changed, submit the same packed quads
// with today's GPU state. Global lightmap uploads can change every tick.
// Keep the cache bounded and write misses straight into their final slot.
struct alignas(128) QuadBatch {
    uint64_t owner,pos,uv,rgb;
    unsigned count,epoch;
    int width,height;
    Values view,proj;
    Vec factor,bias,add;
    float texels[6*6*4];
    // A removed face has base 255. Every other entry points to the
    // first of its four retained vertices (0..252). Fits in the padding
    // before vertices, including the compacted draw count.
    uint8_t base[corners::batch/6];
    unsigned kept;
    alignas(128) gpu::Vertex vertices[corners::batch/6*4];

    bool reuse(const Source& s,const Values* u,const Texture& t,unsigned n,
               gpu::Vertex*& destination,bool& relight,bool eligible,bool fresh) {
        unsigned x,z,dx,dz;
        if(!s.plan->lightBounds(t.w,t.h,x,z,dx,dz)) return false;
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
        ++quadStats.retained;
#endif
        const auto* row=t.light.data()+4*(z*t.w+x);
        const unsigned step=dx*4;
        const unsigned bytes=step*sizeof(float);
        const bool sameView=!std::memcmp(&view,&u[View],sizeof view) &&
                            !std::memcmp(&proj,&u[Proj],sizeof proj);
        if(!sameView) {
            // Avoid writing a new snapshot on every frame of a pan.
            view=u[View]; proj=u[Proj];
            count=0;
            return false;
        }
        destination=vertices;
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
        ++quadStats.same;
#endif
        // A first-frame fallback can only populate a full stream.
        // Rebuild it when the actual mask arrives. Never reuse a cropped
        // layout for disabled culling, a reflected winding or a small view.
        relight=count==n && (kept==n/6*4 ? !fresh : eligible) && epoch==corners::contextEpoch &&
                pos==s.pos.version && uv==s.uv.version && rgb==s.rgb.version;
        if(relight && width==t.w && height==t.h &&
           !std::memcmp(factor.data(),u[Factor].v,sizeof factor) &&
           !std::memcmp(bias.data(),u[Light].v,sizeof bias) &&
           !std::memcmp(add.data(),u[Add].v,sizeof add)) {
            unsigned i=0;
            while(i<dz && !std::memcmp(texels+step*i,row+4*t.w*i,bytes)) ++i;
            if(i==dz) return true;
        }
        if(!relight) kept=n/6*4;
        count=n; epoch=corners::contextEpoch;
        pos=s.pos.version; uv=s.uv.version; rgb=s.rgb.version;
        width=t.w; height=t.h;
        factor=value(u[Factor]); bias=value(u[Light]); add=value(u[Add]);
        for(unsigned i=0;i<dz;++i) std::memcpy(texels+step*i,row+4*t.w*i,bytes);
        return false;
    }
};
static_assert(sizeof(QuadBatch)*64<=704*1024);
// White and tinted draws share the same vertex pool. The color buffer
// revision is part of the key.
QuadBatch quadCache[64]{};
QuadBatch& batchFor(const Source& s) {
    // GL names also include three buffers per chunk. Assign a slot on
    // demand so nearby VAOs with a common stride don't evict each other.
    static unsigned next=0;
    auto& slot=s.plan->quadSlot;
    if(quadCache[slot].owner!=s.pos.version) {
        slot=next++%64;
        quadCache[slot].owner=s.pos.version;
    }
    return quadCache[slot];
}
unsigned ditherLevel(const Program& p) {
    if(!p.dithered) return 10;
    float amount=p.u[Dither][0];
    if(!(amount>0)) return 0;
    unsigned level=1;
    for(float threshold=1.f/16;level<10 && threshold<amount;threshold*=2) ++level;
    return level;
}
struct Batch {
    const Program& p;
    const Values* u;
    Source source;
    State state;
    Texture *texture=nullptr,*light=nullptr;
    picking::Draw id{picking::Role::Skip};
    picking::AlphaMask mask{};
    gpu::Vertex vertices[corners::batch];
    gpu::Bias biases[corners::batch];
    size_t count=0;
    bool ok=true, compose=false, scene=false;
    explicit Batch(const Program& prog):p(prog),u(prog.u),state(currentState()){}
    bool setup(unsigned limit) {
        if(!source.init(p,limit)) return false;
        const auto kind=p.kind;
        const bool sprite=kind==Pipeline::Sprite;
        if(kind==Pipeline::World || kind==Pipeline::Image || kind==Pipeline::Frame ||
           kind==Pipeline::Sky || sprite) {
            const int unit=int(u[kind==Pipeline::World?Textures:Tex][0]);
            if(unit<0||unit>=8) return false;
            texture=findTexture(ctx.units[unit]);
            if(!texture || !texture->w || texture->depth) return false;
            if(!pick) {
                if(!syncTexture(*texture)) return false;
                state.texture=texture->device;
                state.linear=texture->linear;
                state.repeat=texture->repeat;
                state.alphaTest=sprite;
                compose=(sprite || kind==Pipeline::World) &&
                    ((u[FogDistance][0]>0 && u[FogColor][3]!=0) ||
                     u[Add][0]!=0 || u[Add][1]!=0 || u[Add][2]!=0 || u[Add][3]!=0);
                // Subimages can now write directly to a fenced GPU allocation.
                if(!texture->rgba.empty() && (sprite || kind==Pipeline::Image ||
                   kind==Pipeline::World || kind==Pipeline::Sky)) Bytes{}.swap(texture->rgba);
            }
        }
        if(pick) {
            if(kind==Pipeline::Occluder) id.role=picking::Role::Occluder;
            else if(kind==Pipeline::Voxel || sprite) {
                id.role=picking::Role::Entity;
                for(unsigned i=0;i<4;++i) id.uid|=channel(u[Add][i])<<(8*i);
                if(sprite && !texture->rgba.empty()){
                    // Before the first upload read the source directly.
                    mask={texture->rgba.data()+3,texture->rgba.size()-3,size_t(texture->w)*4,4,
                          unsigned(texture->w),unsigned(texture->h)};
                    id.coverage=&mask;
                } else if(sprite && !texture->alpha.empty()){
                    mask={texture->alpha.data(),texture->alpha.size(),texture->alphaPitch(),1,
                          unsigned(texture->w),unsigned(texture->h),true};
                    id.coverage=&mask;
                }
                id.dither=ditherLevel(p);
            }
            id.depthWrite=state.depthWrite; id.cullBack=state.cullBack; id.farDepth=state.farDepth;
            return true;
        } else if(p.dithered) state.blend=true;
        int slot=int(u[Lightmap][0]);
        if(slot>=0 && slot<8 && !p.bright) light=findTexture(ctx.units[slot]);
#ifndef BARONY_PS3_LINEAR_SCENE
        scene=!pick && (kind==Pipeline::World || kind==Pipeline::Voxel || sprite)
            && light && !light->light.empty() && u[MapDims][0]>0 && u[MapDims][1]>0;
#endif
        return true;
    }
    void pickModel(unsigned first,unsigned end) const {
        auto box=bounds(source.model);
        box.transform(u[Model]);
        box.transform(u[View]);
        box.transform(u[Proj]);
        if(!pick->mayCover(PickBox::clip(box.low),PickBox::clip(box.high))) {
#ifdef BARONY_PS3_DEBUG_PROFILE
            query.rejected+=end-first;
#endif
            return;
        }
        auto position=[&](unsigned i) {
            const auto v=source.model.vertex(i);
            return PickBox::clip(mul(u[Proj],mul(u[View],mul(u[Model],{v.x,v.y,v.z,1}))));
        };
        // Packed faces expand as [0,2,3,0,1,2]. Reuse the two diagonal
        // vertices without changing either triangle's original winding.
        for(unsigned i=first;i<end;i+=6) {
            const auto a=position(i),b=position(i+1),c=position(i+2),d=position(i+4);
            if(state.frontCW) {
                pick->submit(id,a,c,b);
                pick->submit(id,a,b,d);
            } else {
                pick->submit(id,a,b,c);
                pick->submit(id,a,d,b);
            }
        }
    }
    template<bool fixedWorld=false>
    Vertex convert(unsigned i,const Vec* gridLight=nullptr) const {
        Vec pos,uv={},rgb={1,1,1,1},offset{};
        if constexpr(fixedWorld) {
            // World submission has already validated all three strides.
            // Avoid variable-sized memcpy calls for the common 3/2/3 case.
            pos[3]=1;
            std::memcpy(pos.data(),source.pos.bytes+i*12,12);
            std::memcpy(uv.data(),source.uv.bytes+i*8,8);
            std::memcpy(rgb.data(),source.rgb.bytes+i*12,12);
        } else if(source.model.data) {
            auto v=source.model.vertex(i);
            pos={v.x,v.y,v.z,1};
            rgb={v.r,v.g,v.b,1};
        } else {
            pos=source.pos.get(i);
            uv=source.uv.get(i);
            rgb=source.rgb.get(i,rgb);
        }
        const auto kind=fixedWorld ? Pipeline::World : p.kind;
        Vec clip;
        if(kind==Pipeline::Frame){
            clip=pos;
            rgb=value(u[Brightness]);
        } else if(kind==Pipeline::Line) {
            clip=mul(u[Proj],mul(u[i?Matrix1:Matrix0],pos));
            rgb=value(u[Color]);
        } else if(kind==Pipeline::Image || kind==Pipeline::Minimap) {
            clip=mul(u[Proj],mul(u[View],pos));
            rgb=value(u[Color]);
            if(kind==Pipeline::Image) uv=mul(u[Section],uv);
        } else if(kind==Pipeline::Sky) {
            pos[3]=0;
            auto view=mul(u[View],pos);
            view[3]=1;
            clip=mul(u[Proj],view);
            const float shift=u[Scroll][rgb[3]>.75f?0:1];
            uv[0]+=shift; uv[1]+=shift;
            for(unsigned j=0;j<4;j++) rgb[j]*=u[Factor][j];
        } else {
            const bool world=kind==Pipeline::World || kind==Pipeline::Occluder;
            if(!world) pos=mul(u[Model],pos);
            clip=mul(u[Proj],mul(u[View],pos));
            if(fixedWorld || !pick) {
                if(world) ps3::tiles::resolve(uv[0],uv[1]);
                if(kind==Pipeline::Voxel) {
                    rgb[3]=0;
                    rgb=mul(u[Remap],rgb);
                    rgb[3]=1;
                }
                if(fixedWorld && gridLight) {
                    for(int j=0;j<4;++j) rgb[j]*=(*gridLight)[j];
                } else {
                    auto lm=lighting(light,pos,u[MapDims]);
                    for(int j=0;j<4;++j) rgb[j]*=u[Factor][j]*(lm[j]+u[Light][j]);
                }
                if(compose) offset=value(u[Add]);
                else for(int j=0;j<4;++j) rgb[j]+=u[Add][j];
                if(u[FogDistance][0]>0) {
                    float dist=0;
                    for(int j=0;j<3;j++) { float d=pos[j]-u[Camera][j]; dist+=d*d; }
                    const float f=std::min(1.f,std::sqrt(dist)/u[FogDistance][0])*u[FogColor][3];
                    for(int j=0;j<3;j++) {
                        // Keep the fog and additive terms outside the texel
                        // multiplication. Fog never changes output alpha.
                        if(compose) {
                            rgb[j]*=1-f;
                            offset[j]+=f*(u[FogColor][j]-offset[j]);
                        } else rgb[j]+=f*(u[FogColor][j]-rgb[j]);
                    }
                }
                if(p.dithered){
                    const float opacity=models::opacity(p);
                    rgb[3]*=opacity;
                    offset[3]*=opacity;
                }
            }
        }
        if(texture && texture->target) uv[1]=1-uv[1];
        return {{clip[0],clip[1],clip[2],clip[3],uv[0],uv[1],rgb[0],rgb[1],rgb[2],rgb[3]},
                {offset[0],offset[1],offset[2],offset[3]}};
    }
    // The depth-only draw has no texture, alpha test or color writes.
    // Preserve every triangle and all four clip components, including
    // points crossing the eye plane, but skip the fragment attributes.
    void depthWorld(const uint16_t* refs,unsigned end) {
        worldClips.begin(u);
        for(unsigned base=0;base<end && ok;base+=corners::batch) {
            const unsigned n=std::min(end-base,corners::batch);
            for(unsigned j=0;j<n;++j) {
                const unsigned i=base+j,prior=refs[i];
                if(prior<j) {
                    vertices[j]=vertices[prior];
                } else {
                    const auto clip=worldClips.get(prior,source.pos.bytes+i*12);
                    vertices[j]={clip[0],clip[1],clip[2],clip[3],0,0,1,1,1,1};
                }
            }
            count=n;
#ifdef BARONY_TEST_WORLD_CHUNKS
            corners::depthVertices+=n;
#endif
            flush();
        }
    }
    template<bool white>
    void tileVertex(gpu::Vertex& v,unsigned i,unsigned ref,GridLighting& grid,const gpu::Vertex* duplicate) {
        auto* dst=reinterpret_cast<unsigned char*>(&v);
        constexpr unsigned uvOffset=offsetof(gpu::Vertex,u);
        constexpr unsigned rgbOffset=offsetof(gpu::Vertex,r);
        if(duplicate) {
            const auto* src=reinterpret_cast<const unsigned char*>(duplicate);
            std::memcpy(dst,src,uvOffset);
            std::memcpy(dst+rgbOffset,src+rgbOffset,sizeof v-rgbOffset);
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(__PPU__)
            ++corners::hits;
#endif
        } else if(const auto* scale=grid.sample(ref)) {
            const auto clip=worldClips.get(ref,source.pos.bytes+i*12);
            Vec rgb={1,1,1,1};
            if constexpr(!white) std::memcpy(rgb.data(),source.rgb.bytes+i*12,12);
            v.x=clip[0]; v.y=clip[1]; v.z=clip[2]; v.w=clip[3];
            for(unsigned k=0;k<4;++k) {
                rgb[k]*=(*scale)[k];
                rgb[k]+=u[Add][k];
            }
            v.r=rgb[0]; v.g=rgb[1]; v.b=rgb[2]; v.a=rgb[3];
#ifdef BARONY_TEST_WORLD_CHUNKS
            ++corners::direct;
#endif
        } else {
            v=convert<true>(i);
            return;
        }
        constexpr unsigned uvSize=2*sizeof(float);
        static_assert(rgbOffset-uvOffset==uvSize);
        std::memcpy(dst+uvOffset,source.uv.bytes+i*uvSize,uvSize);
    }
#if defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)
    template<bool white>
    void filteredWorld(const uint16_t* refs,unsigned n,GridLighting& grid,const uint32_t* drop,
                       gpu::Vertex* output,QuadBatch* retained) {
        // A dropped face can own a corner used by a visible one. The
        // first surviving duplicate then supplies the same XYZ/RGB and
        // always uses its own original UV. No vertex is re-ordered.
        static_assert(corners::batch/6==WORLD_FACES && WORLD_FACES*4==256);
        uint8_t emitted[256];
        std::memset(emitted,255,sizeof emitted);
        unsigned next=0;
        worldClips.begin(u);
        for(unsigned q=0;q<n;++q) {
            if(retained) retained->base[q]=drop[q] ? 255 : uint8_t(next);
            if(drop[q]) continue;
            for(unsigned j=q*4;j<q*4+4;++j) {
                const unsigned owner=refs[j]<j ? refs[j] : j;
                const unsigned prior=emitted[owner];
                const unsigned i=j+2*((j+1)/4);
                tileVertex<white>(output[next],i,refs[owner],grid,prior==255 ? nullptr : &output[prior]);
                emitted[owner]=uint8_t(next++);
            }
        }
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
        recordMask(n,next/4);
#endif
        if(retained) retained->kept=next;
        if(next) {
            BNY_RENDER_TIMER(Upload);
            ok=gpu::drawQuads(state,output,next,scene);
        }
    }
#endif
    template<bool white,bool filtered>
    void relightWorld(const uint16_t* refs,unsigned n,GridLighting& grid,QuadBatch& batch) {
        // Move just RGB/alpha. Sharing a position never implies sharing
        // UVs, nor does it imply the original owner survived the mask.
        auto* output=batch.vertices;
        for(unsigned q=0;q<n;++q) {
            const unsigned base=filtered ? batch.base[q] : q*4;
            if(base==255) continue;
            for(unsigned k=0;k<4;++k) {
                const unsigned j=q*4+k, ref=refs[j];
                if(ref<j) {
                    const unsigned owner=filtered ? batch.base[ref/4] : ref&~3u;
                    if(owner!=255) {
                        std::memcpy(&output[base+k].r,&output[owner+(ref&3)].r,sizeof(Vec));
                        continue;
                    }
                }
                Vec rgb={1,1,1,1};
                if constexpr(!white) {
                    const unsigned i=j+2*((j+1)/4);
                    std::memcpy(rgb.data(),source.rgb.bytes+i*12,12);
                }
                const auto& scale=*grid.sample(ref<j ? refs[ref] : ref);
                for(unsigned c=0;c<4;++c) {
                    rgb[c]*=scale[c];
                    rgb[c]+=u[Add][c];
                }
                std::memcpy(&output[base+k].r,rgb.data(),sizeof rgb);
            }
        }
    }
    // The ordinary opaque dungeon path needs neither animated atlas lookups
    // nor a second bias stream. Keep both matrix multiplies and the final
    // Add, including its signed-zero behavior, in convert() order.
    template<bool white,bool quads=false>
    void plainWorld(const uint16_t* refs,unsigned end,GridLighting& grid) {
        auto* output=vertices;
        if constexpr(quads) {
            if(end>=48 && end<=corners::batch) {
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
                ++quadStats.tries;
#endif
                bool relight=false;
                auto& batch=batchFor(source);
#if defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)
                const bool eligible=world::batch.active && state.cullBack && !state.frontCW &&
                    state.viewport.w>=1024 && state.viewport.h>=600;
                const auto* mask=eligible ? world::batch.select(source.plan->quadSlot,source.pos.bytes,
                        source.pos.version,end/6,u[View].v,u[Proj].v) : nullptr;
#else
                constexpr bool eligible=false;
                constexpr const uint32_t* mask=nullptr;
#endif
                if(batch.reuse(source,u,*grid.light,end,output,relight,eligible,mask!=nullptr)) {
                    BNY_RENDER_TIMER(Upload);
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
                    ++quadStats.used;
                    if(batch.kept!=end/6*4) recordMask(end/6,batch.kept/4);
#endif
#ifdef BARONY_TEST_WORLD_CHUNKS
                    ++corners::reusedChunks;
#endif
                    if(batch.kept) ok=gpu::drawQuads(state,output,batch.kept,scene);
                    return;
                }
                if(relight) {
                    // Same projected vertices, new lighting. lightBounds
                    // verified every non-duplicate has a grid coordinate.
                    // Retain all clip and UV bytes, including signed zeros.
                    if(batch.kept!=end/6*4) {
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
                        recordMask(end/6,batch.kept/4);
                        ++quadStats.relit;
#endif
#ifdef BARONY_TEST_WORLD_CHUNKS
                        if(batch.kept) ++corners::filteredRelights;
#endif
                        relightWorld<white,true>(refs,end/6,grid,batch);
                    } else relightWorld<white,false>(refs,end/6,grid,batch);
                    if(batch.kept) {
                        BNY_RENDER_TIMER(Upload);
                        ok=gpu::drawQuads(state,output,batch.kept,scene);
                    }
                    return;
                }
#if defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)
                if(mask) return filteredWorld<white>(refs,end/6,grid,mask,output,
                                                     output==vertices ? nullptr : &batch);
#endif
            }
        }
        worldClips.begin(u);
        constexpr unsigned batch=quads ? corners::batch/6*4 : corners::batch;
        if constexpr(quads) end=end/6*4;
        for(unsigned base=0;base<end && ok;base+=batch) {
            const unsigned n=std::min(end-base,batch);
            for(unsigned j=0;j<n;++j) {
                const unsigned r=base+j,prior=refs[r];
                // ABC, ACD becomes ABCD. Skip two inputs before each D,
                // mapping 0,1,2,3 to 0,1,2,5 without a per-vertex branch.
                const unsigned i=quads ? r+2*((r+1)/4) : r;
                tileVertex<white>(output[j],i,prior,grid,prior<j ? &output[prior] : nullptr);
            }
            if constexpr(quads) {
                BNY_RENDER_TIMER(Upload);
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(__PPU__)
                corners::hits+=n/2;
#endif
                ok=gpu::drawQuads(state,output,n,scene);
            } else {
                count=n;
                flush();
            }
        }
    }
    void indexedWorld(const uint16_t* refs,unsigned end) {
        // References to earlier vertices are relative to this flush.
        if(cover::world.recording && !scene_check::reference) {
            if(canPrimeDepth()) depthWorld(refs,end);
            return;
        }
        const bool flip=texture && texture->target;
        GridLighting grid(light,u);
        if(!scene_check::reference && grid.light && !compose && !p.dithered &&
           !flip && u[FogDistance][0]<=0 && source.plan->plainUVs(source.uv.bytes,source.uv.version)) {
            if(source.plan->quads(source.uv.bytes,source.uv.version)) {
                auto* packed=source.plan->quadRefs();
                if(source.plan->allWhite()) return plainWorld<true,true>(packed,end,grid);
                return plainWorld<false,true>(packed,end,grid);
            }
            if(source.plan->allWhite()) return plainWorld<true>(refs,end,grid);
            return plainWorld<false>(refs,end,grid);
        }
        for(unsigned base=0;base<end && ok;base+=corners::batch) {
            const unsigned n=std::min(end-base,corners::batch);
            for(unsigned j=0;j<n;++j) {
                const unsigned i=base+j,prior=refs[i];
                auto& v=vertices[j];
                if(prior==j || (prior&corners::grid)) {
                    const auto point=convert<true>(i,scene_check::reference ? nullptr : grid.sample(prior));
                    v=point;
                    if(compose) biases[j]=point.bias;
                } else {
                    v=vertices[prior];
                    if(compose) biases[j]=biases[prior];
                    float uv[2];
                    std::memcpy(uv,source.uv.bytes+i*sizeof(uv),sizeof(uv));
                    ps3::tiles::resolve(uv[0],uv[1]);
                    v.u=uv[0]; v.v=flip ? 1-uv[1] : uv[1];
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(__PPU__)
                    ++corners::hits;
#endif
                }
            }
            count=n;
            flush();
        }
    }
    void world(unsigned first,unsigned end) {
        BNY_RENDER_TIMER(World);
        if(corners::indexed && !first && !(end%3) && source.plan) {
            if(auto* refs=source.plan->get(end,source.pos.bytes,source.pos.version,
                                          source.rgb.bytes,source.rgb.version)) {
                indexedWorld(refs,end);
                return;
            }
        }
        // Adjacent tile faces share positions and lighting, often with
        // different UVs. Only reuse results from this draw's immutable
        // streams and uniforms. A collision must match both byte strings.
        unsigned prior[corners::slots]{};
        Vertex saved[corners::slots];
        auto point=[&](unsigned i) -> Vertex {
            constexpr size_t stride=3*sizeof(float);
            const auto* position=source.pos.bytes+i*stride;
            const auto* color=source.rgb.bytes+i*stride;
            uint32_t xyz[3];
            std::memcpy(xyz,position,sizeof(xyz));
            const uint32_t hash=xyz[0]*0x45d9f3bu+xyz[1]*0x119de1f3u+xyz[2]*0x3449f5u;
            const unsigned slot=hash>>(32-corners::bits);
            if(prior[slot]) {
                const auto offset=(prior[slot]-1)*stride;
                if(!std::memcmp(position,source.pos.bytes+offset,stride) &&
                   !std::memcmp(color,source.rgb.bytes+offset,stride)) {
#if defined(BARONY_PS3_DEBUG_PROFILE) && !defined(__PPU__)
                    ++corners::hits;
#endif
                    auto v=saved[slot];
                    float uv[2];
                    std::memcpy(uv,source.uv.bytes+i*sizeof(uv),sizeof(uv));
                    ps3::tiles::resolve(uv[0],uv[1]);
                    v.u=uv[0]; v.v=texture && texture->target ? 1-uv[1] : uv[1];
                    return v;
                }
            }
            prior[slot]=i+1;
            return saved[slot]=convert(i);
        };
        for(unsigned i=first;i+2<end && ok;i+=3)
            triangle(point(i),point(i+1),point(i+2));
    }
    bool canPrimeDepth() const {
        return p.kind==Pipeline::World && !p.dithered && !state.blend && !state.alphaTest &&
            state.depthWrite && cover::world.eligible(state);
    }
    void flush(){
        if(count && ok) {
            const auto* bias=compose ? biases : nullptr;
            if(cover::world.recording) {
                if(canPrimeDepth()) {
                    ok=gpu::primeDepth(state,vertices,count);
                    if(ok) cover::world.record(state,vertices,unsigned(count));
                }
            } else {
                ok=scene ? gpu::drawScene(state,vertices,count,bias) : gpu::draw(state,vertices,count,bias);
            }
        }
        count=0;
    }
    static picking::Vertex toPick(const Vertex& v){return {v.x,v.y,v.z,v.w,v.u,v.v};}
    void triangle(const Vertex& a,const Vertex& b,const Vertex& c) {
        if(pick) {
            if(state.frontCW) pick->submit(id,toPick(a),toPick(c),toPick(b));
            else pick->submit(id,toPick(a),toPick(b),toPick(c));
            return;
        }
        if(compose) {
            biases[count]=a.bias;
            biases[count+1]=b.bias;
            biases[count+2]=c.bias;
        }
        vertices[count++]=a; vertices[count++]=b; vertices[count++]=c;
        if(count==corners::batch) flush();
    }
    void line(Vertex a,Vertex b) {
        if(a.w<=0||b.w<=0||!state.viewport.w||!state.viewport.h) return;
        float dx=(b.x/b.w-a.x/a.w)*state.viewport.w;
        float dy=(b.y/b.w-a.y/a.w)*state.viewport.h;
        float len=std::sqrt(dx*dx+dy*dy);
        if(!(len>0)) return;
        float nx=-dy/(len*state.viewport.w), ny=dx/(len*state.viewport.h);
        auto shift=[&](Vertex v,float k){v.x+=nx*v.w*k;v.y+=ny*v.w*k;return v;};
        state.cullBack=false;
        auto a0=shift(a,-1),a1=shift(a,1),b0=shift(b,-1),b1=shift(b,1);
        triangle(a0,a1,b0); triangle(b0,a1,b1);
        if(ctx.smoothLines) {
            state.blend=true;
            for(float sign:{-1.f,1.f}) {
                auto x=shift(a,sign),y=shift(b,sign),z=shift(a,sign*2),w=shift(b,sign*2);
                z.a=w.a=0;
                triangle(x,y,z); triangle(z,y,w);
            }
        }
    }
    void arc(unsigned i) {
        auto center=source.pos.get(i);
        auto vertex=[&](float x,float y,Uniform col) {
            auto v=mul(u[Proj],mul(u[View],{x,-y,0,1}));
            auto& c=u[col];
            return Vertex{{v[0],v[1],v[2],v[3],0,0,c[0],c[1],c[2],c[3]},{}};
        };
        float lo=u[Angle1][0], hi=u[Angle2][0];
        auto outer=[&](float a){
            float t=(a-lo)/(hi-lo),r=u[Radius1][0]*(1-t)+u[Radius2][0]*t;
            a*=.01745329252f;
            return vertex(center[0]+r*std::cos(a),center[1]+r*std::sin(a),Outer);
        };
        const auto c=vertex(center[0],center[1],Inner);
        for(float a=hi;a>lo && a>hi-720.f;a-=2.f) triangle(c,outer(a),outer(a-2));
    }
};
}
void setPickSample(picking::Sample* sample){
    pick=sample;
#ifdef BARONY_PS3_DEBUG_PROFILE
    if(sample) query={cost.selection,timeUs(),0};
#endif
}
bool pickingActive(){return pick!=nullptr;}
#if defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)
void beginWorldMasks() {
    auto* s=ctx.bound;
    if(!pick && !scene_check::reference && s && s->kind==Pipeline::World && !s->dithered)
        world::batch.begin(s->u[View].v,s->u[Proj].v,corners::contextEpoch);
}
void endWorldMasks() { world::batch.end(); }
#endif
#ifdef BARONY_PS3_DEBUG_PROFILE
void profilePick(unsigned tick,const picking::Rect& camera) {
    static unsigned index=0,lines=0,lastUID=0;
    if(!pick || lines>=128) return;
    const unsigned elapsed=unsigned(timeUs()-query.start);
    const auto pixel=pick->location();
    const unsigned uid=pick->uid();
    ++index;
    // Retain target changes and occasional steady-state samples. Repeated
    // highlight polls must not flood TTY or consume the action trace.
    if(index>8 && index%64 && uid==lastUID && pick->error()==picking::Error::None) return;
    char line[256];
    const int n=std::snprintf(line,sizeof(line),
        "BNY_PICK n=%u t=%u view=%d,%d,%d,%d at=%d,%d uid=%u error=%u us=%u "
        "calls=%u vertices=%u rejected=%u\n",
        index,tick,camera.x,camera.y,camera.width,camera.height,pixel.x,pixel.y,
        uid,unsigned(pick->error()),elapsed,cost.selection.calls-query.before.calls,
        cost.selection.vertices-query.before.vertices,query.rejected);
    if(n>0 && n<int(sizeof(line))) platform::log(line);
    lastUID=uid;
    ++lines;
}
void profileLight(const float* pixels,int w,int h,int x,int y,float factor) {
    if(!pixels || w<1 || h<1) return;
    const int offset=4*(std::clamp(x,0,w-1)+w*std::clamp(y,0,h-1));
    auto milli=[](float v){return unsigned(std::clamp(v,0.f,1000.f)*1000+.5f);};
    for(unsigned j=0;j<3;++j) cost.camera[j]=milli(pixels[offset+j]);
    float peak=0;
    for(int i=0;i<w*h*4;i+=4)
        for(int j=0;j<3;++j) peak=std::max(peak,pixels[i+j]);
    cost.peakLight=milli(peak);
    cost.factor=milli(factor);
}
void profileFrame(unsigned tick,bool menu) {
    static unsigned segment=0,lines=0,frame=0;
#ifdef __PPU__
    if(!frame) {
        auto* marker=std::fopen("/app_home/world-corners.txt","rb");
        corners::enabled=!marker || debug::requested(marker);
        if(marker && std::fclose(marker)) corners::enabled=false;
        char line[64];
        std::snprintf(line,sizeof(line),"BNY_WORLD corners=%d slots=%u\n",
                      int(corners::enabled),corners::slots);
        platform::log(line);
    }
#endif
    static bool wasMenu=false;
    static gpu::mesh::Stats previous{};
    static gpu::detail::QueueStats oldQueue{};
    const auto cache=gpu::mesh::stats();
    const auto queue=gpu::detail::queueStats;
    ++frame;
#if defined(__PPU__) && !defined(NDEBUG)
    // Count completed flips, not queued presents. Values are cumulative,
    // including loading screens. Compare two samples inside one steady run.
    const auto& flip=gpu::detail::flipState;
    if (flip.enabled && (frame<=3 || !(frame%60))) {
        char line[320];
        const int n=std::snprintf(line,sizeof(line),
            "BNY_FLIP f=%u t=%u sent=%u done=%u stamp=%lld blank=%llu "
            "cadence=%u,%u,%u,%u age=%llu wait=%llu wraps=%u fifo=%llu\n",
            frame,tick,flip.submitted,flip.completed,(long long)flip.lastUs,
            (unsigned long long)flip.blanks,flip.single,flip.doubled,flip.longer,flip.invalid,
            (unsigned long long)flip.ageUs,(unsigned long long)flip.waitUs,
            queue.wraps,(unsigned long long)queue.waitUs);
        if(n>0 && n<int(sizeof(line))) platform::log(line);
    }
#endif
    if(menu!=wasMenu) { segment=0; wasMenu=menu; }
    if(lines<512 && (cost.world.calls || cost.voxel.calls || cost.culledCalls) &&
       (++segment<=8 || segment%30==0)) {
        char line[512];
        const int n=std::snprintf(line,sizeof(line),
            "BNY_DRAW f=%u t=%u menu=%d w=%u,%u,%u v=%u,%u,%u s=%u,%u,%u "
            "ui=%u,%u,%u pick=%u,%u,%u model=%u,%u light=%u,%u,%u peak=%u factor=%u "
            "cache=%u,%u,%u,%u,%u fifo=%u,%u,%u culled=%u,%u\n",
            frame,tick,int(menu),cost.world.calls,cost.world.vertices,cost.world.us(),
            cost.voxel.calls,cost.voxel.vertices,cost.voxel.us(),
            cost.sprite.calls,cost.sprite.vertices,cost.sprite.us(),
            cost.ui.calls,cost.ui.vertices,cost.ui.us(),
            cost.selection.calls,cost.selection.vertices,cost.selection.us(),
            cost.peakModel,cost.peakVertices,cost.camera[0],cost.camera[1],cost.camera[2],
            cost.peakLight,cost.factor,cache.hits-previous.hits,cache.misses-previous.misses,
            cache.uploaded-previous.uploaded,cache.used,cache.wraps-previous.wraps,
            queue.kicks-oldQueue.kicks,queue.wraps-oldQueue.wraps,unsigned(queue.waitUs-oldQueue.waitUs),
            cost.culledCalls,cost.culledVertices);
        if(n>0 && n<int(sizeof(line))) platform::log(line);
        ++lines;
    }
    previous=cache;
    oldQueue=queue;
#if defined(__PPU__) && !defined(NDEBUG)
    {
        using namespace barony::metrics::render_cost;
        if(sample.active && sample.calls[Entities]) {
            char line[256];
            std::snprintf(line,sizeof line,
                "BNY_RENDER f=%u entities=%u vox=%u,%u sprites=%u,%u matrix=%u light=%u "
                "submit=%u cull=%u world=%u quads=%u,%u\n",frame,sample.us(Entities),
                sample.calls[Voxel],sample.us(Voxel),sample.calls[Sprite],sample.us(Sprite),
                sample.us(Matrix),sample.us(metrics::render_cost::Light),sample.us(Submit),sample.us(Cull),
                sample.us(World),sample.calls[Upload],sample.us(Upload));
            platform::log(line);
            std::snprintf(line,sizeof line,"BNY_MODELCOST f=%u faces=%u blocks=%u emit=%u calls=%u\n",
                frame,sample.us(Faces),sample.us(Blocks),sample.us(MeshDraw),sample.calls[MeshDraw]);
            platform::log(line);
            if(quadStats.tries) {
                std::snprintf(line,sizeof line,"BNY_QUADS f=%u tested=%u bounded=%u fixed=%u reused=%u\n",
                    frame,quadStats.tries,quadStats.retained,quadStats.same,quadStats.used);
                platform::log(line);
                std::snprintf(line,sizeof line,"BNY_WORLD_MASK f=%u faces=%u skipped=%u relit=%u in=%u out=%u\n",
                    frame,quadStats.masked,quadStats.skipped,quadStats.relit,quadStats.inside,quadStats.outside);
                platform::log(line);
            }
        }
        quadStats={};
        sample={};
        sample.active=!menu && frame%30==29 && lines<512;
    }
#endif
    cost={};
}
#endif
// Image::draw uses a unit rectangle, a diagonal scale and an orthographic
// projection. Resolve its four corners directly. Preserve the original
// triangle order, sampler and hardware viewport (including split screen).
bool imageQuad(Rect src, Rect dst, int tw, int th, int w, int h) {
    if(pick || !tw || !th || !w || !h) return false;
    const auto* shader=ctx.bound;
    if(!shader || shader->kind!=Pipeline::Image) return false;
    const auto& u=shader->u;
    if(u[Tex][0]!=0) return false;
    Texture* t=findTexture(ctx.units[0]);
    if(!t || !t->w || t->depth) return false;
#ifdef BARONY_PS3_DEBUG_PROFILE
    DrawCost profile(Pipeline::Image,6);
#endif
    if(!syncTexture(*t)) { fail(GL_INVALID_OPERATION); return true; }
    if(!t->rgba.empty()) Bytes{}.swap(t->rgba);
    State s=currentState();
    s.texture=t->device;
    s.linear=t->linear;
    s.repeat=t->repeat;
    s.alphaTest=false;
    const auto& c=u[Color];
    const float sx=2.f/w, sy=2.f/h;
    const float left=dst.x*sx-1.f, right=(float(dst.x)+dst.w)*sx-1.f;
    const float top=(float(h)-dst.y)*sy-1.f, bottom=(float(h)-dst.y-dst.h)*sy-1.f;
    const float u0=float(src.x)/tw, u1=u0+float(src.w)/tw;
    const float v0=float(src.y)/th, v1=v0+float(src.h)/th;
    const auto vertex=[&](float x,float y,float a,float b){
        return gpu::Vertex{x,y,0,1,a,t->target ? 1.f-b : b,c[0],c[1],c[2],c[3]};
    };
    const auto bl=vertex(left,bottom,u0,v1), tr=vertex(right,top,u1,v0);
    const gpu::Vertex quad[]={bl,vertex(right,bottom,u1,v1),tr,bl,tr,vertex(left,top,u0,v0)};
    if(!gpu::draw(s,quad,6)) fail(GL_INVALID_OPERATION);
    return true;
}

void submit(GLenum mode, GLint first, GLsizei count) {
    if(first<0||count<0){fail(GL_INVALID_VALUE);return;}
    if(!count) return;
    auto* shader=ctx.bound;
    if(!shader){fail(GL_INVALID_OPERATION);return;}
#ifdef BARONY_PS3_DEBUG_PROFILE
    DrawCost profile(shader->kind,count);
#endif
    Batch b(*shader);
    const unsigned end=unsigned(first)+count;
    if(!b.setup(end)){fail(GL_INVALID_OPERATION);return;}
    switch(mode){
    case GL_TRIANGLES:
        if(pick && b.source.model.data && first%6==0 && count%6==0) {
            b.pickModel(first,end);
            return;
        }
#ifndef BARONY_PS3_CPU_MODELS
        if(!pick && first==0 && b.source.model.data && end==b.source.model.vertexCount()) {
            BNY_RENDER_TIMER(Submit);
#ifdef __PPU__
            roof::startVoxels();
#endif
            BNY_RENDER_TIMER(Cull);
#if defined(__PPU__) || defined(BARONY_TEST_WORLD_MASK)
            const unsigned code=sceneryCell(b.source.model,b.u);
            const bool outside=code==WORLD_OUT,inside=code==WORLD_IN;
#else
            constexpr bool outside=false,inside=false;
#endif
            const auto mvp=outside ? Values{} : models::product(b.u[Proj],models::product(b.u[View],b.u[Model]));
            if(outside || (!inside && bounds(b.source.model).offscreen(mvp,b.u,&b.state,end))) {
#ifdef BARONY_PS3_DEBUG_PROFILE
                ++cost.culledCalls;
                cost.culledVertices+=count;
                profile.count=0;
#endif
                return;
            }
            BNY_RENDER_END(Cull);
            const auto r=models::draw(b.state,b.p,b.source.model,b.light,b.scene,mvp);
            if(r==gpu::mesh::Result::Drawn) return;
            if(r==gpu::mesh::Result::Failed){fail(GL_INVALID_OPERATION);return;}
        }
#endif
        if(corners::enabled && !pick && b.p.kind==Pipeline::World &&
           b.source.pos.n==3 && b.source.uv.n==2 && b.source.rgb.n==3) {
            b.world(first,end);
            if(roof::layer.recording && !first && b.ok && !b.p.dithered)
                roof::layer.record(b.state,b.source.pos.bytes,end,b.source.pos.version,ctx.array);
            break;
        }
        for(unsigned i=first;i+2<end && b.ok;i+=3)
            b.triangle(b.convert(i),b.convert(i+1),b.convert(i+2));
        break;
    case GL_TRIANGLE_FAN:
        for(unsigned i=first+1;i+1<end && b.ok;++i)
            b.triangle(b.convert(first),b.convert(i),b.convert(i+1));
        break;
    case GL_LINES:
        for(unsigned i=first;i+1<end && b.ok;i+=2) b.line(b.convert(i),b.convert(i+1));
        break;
    case GL_LINE_LOOP:
        for(unsigned i=first;i<end && b.ok;++i) b.line(b.convert(i),b.convert(i+1==end?first:i+1));
        break;
    case GL_POINTS:
        if(b.p.kind!=Pipeline::Arc){fail(GL_INVALID_OPERATION);return;}
        for(unsigned i=first;i<end && b.ok;++i) b.arc(i);
        break;
    default:fail(GL_INVALID_ENUM);return;
    }
    b.flush();
    if(!b.ok) fail(GL_INVALID_OPERATION);
}
} // namespace barony::render
extern "C" void glDrawArrays(GLenum mode,GLint first,GLsizei count){
    barony::render::submit(mode,first,count);
}
