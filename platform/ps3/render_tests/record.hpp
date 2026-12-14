#pragma once
#include "../gpu/gpu.hpp"
#include "../gpu/mesh.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL %s line %d  %s\n", __func__, __LINE__, #condition); \
    std::exit(1); \
} } while (false)

namespace record {
using namespace barony::gpu;
struct Draw {
    State state;
    std::vector<Vertex> vertices;
    uint32_t target;
    std::vector<Bias> bias;
    bool scene=false;
};
struct Image {
    int w, h;
    bool target;
    std::vector<uint8_t> bytes;
    Image(int w, int h, bool target)
        : w(w), h(h), target(target), bytes(size_t(w)*h*4) {}
    uint8_t *at(int x, int y) { return bytes.data() + (y*w+x)*4; }
};
inline std::vector<Draw> draws;
inline unsigned indexedQuads=0;
struct Mesh {
    bool enabled=false, scene=false;
    unsigned calls=0, revision=0;
    State state;
    barony::gpu::mesh::Transform transform;
    std::vector<barony::gpu::mesh::Vertex> vertices;
};
inline Mesh model;
inline std::unordered_map<uint32_t, Image> images;
inline Image display{1280,720,true};
inline State lastClear;
inline bool colorCleared, depthCleared, failUpload;
inline unsigned uploads, releases, next = 0x10001, bound;
inline Image &image(unsigned id) { return id ? images.at(id) : display; }
inline Draw &last() { CHECK(!draws.empty()); return draws.back(); }
inline void reset()
{
    CHECK(!bound && images.empty());
    draws.clear();
    model={};
    lastClear = {};
    uploads = releases = 0;
    colorCleared = depthCleared = failUpload = false;
}
} // namespace record

// Deliberately record submitted geometry, without reproducing the bridge's
// coordinate transforms. Only clears and pixel reads touch the mock target.
namespace barony::gpu {
using namespace record;
int width() { return display.w; }
int height() { return display.h; }
int targetWidth() { return image(bound).w; }
int targetHeight() { return image(bound).h; }
uint32_t upload(int w, int h, const uint8_t *rgba, size_t pitch)
{
    if (failUpload) return 0;
    CHECK(w>0 && h>0 && rgba && pitch>=size_t(w)*4);
    const auto id = next++;
    auto &out = images.try_emplace(id,w,h,false).first->second;
    for (int y=0; y<h; ++y) std::memcpy(out.at(0,y),rgba+y*pitch,4*w);
    ++uploads;
    return id;
}
uint32_t createTarget(int w, int h)
{
    CHECK(w>0 && h>0);
    const auto id = next++;
    images.try_emplace(id,w,h,true);
    return id;
}
bool update(uint32_t id, Rect r, const uint8_t *rgba, size_t pitch)
{
    auto &out=image(id);
    CHECK(!out.target && r.x>=0 && r.y>=0 && r.x+r.w<=out.w && r.y+r.h<=out.h);
    CHECK(rgba && pitch>=size_t(r.w)*4);
    for (int y=0; y<r.h; ++y) std::memcpy(out.at(r.x,r.y+y),rgba+y*pitch,r.w*4);
    ++uploads;
    return true;
}
bool bindTarget(uint32_t id)
{
    if (id && (!images.count(id) || !images.at(id).target)) return false;
    bound = id;
    return true;
}
void release(uint32_t id)
{
    CHECK(id && images.erase(id)==1);
    if (bound==id) bound=0;
    ++releases;
}
bool clear(const State &state, uint32_t argb, bool color, bool depth)
{
    lastClear=state;
    depthCleared=depth && state.depthWrite;
    colorCleared=color;
    if (!color) return true;
    auto &out=image(bound);
    Rect r = state.scissorEnabled ? state.scissor : Rect{0,0,out.w,out.h};
    for (int y=std::max(0,r.y); y<std::min(out.h,r.y+r.h); ++y)
        for (int x=std::max(0,r.x); x<std::min(out.w,r.x+r.w); ++x) {
            auto *p=out.at(x,y);
            p[0]=argb>>16; p[1]=argb>>8; p[2]=argb; p[3]=argb>>24;
        }
    return true;
}
bool readTargetPixels(uint32_t id, Rect r, uint8_t *rgba, size_t pitch)
{
    auto &src=image(id);
    CHECK(src.target && r.x>=0 && r.y>=0 && r.x+r.w<=src.w && r.y+r.h<=src.h);
    CHECK(rgba && pitch>=size_t(r.w)*4);
    for (int y=0; y<r.h; ++y) std::memcpy(rgba+y*pitch,src.at(r.x,r.y+y),r.w*4);
    return true;
}
bool draw(const State &state, const Vertex *vertices, size_t count)
{
    return draw(state,vertices,count,nullptr);
}
bool draw(const State &state, const Vertex *vertices, size_t count, const Bias *bias)
{
    CHECK(vertices && count>0 && count%3==0);
    if (state.texture && (!images.count(state.texture) || state.texture==bound)) return false;
    draws.push_back({state,{vertices,vertices+count},bound,{}});
    if (bias) draws.back().bias.assign(bias,bias+count);
    return true;
}
bool primeDepth(const State& state,const Vertex* vertices,size_t count) {
    return draw(state,vertices,count);
}
bool drawScene(const State &state, const Vertex *vertices, size_t count, const Bias *bias)
{
    if (!draw(state,vertices,count,bias)) return false;
    draws.back().scene=true;
    return true;
}
bool drawQuads(const State& state,const Vertex* v,size_t n,bool scene) {
    CHECK(v && n && n<=256 && !(n%4));
    Vertex data[384];
    unsigned count=0;
    for(unsigned i=0;i<n;i+=4)
        for(unsigned j:{0u,1u,2u,0u,2u,3u}) data[count++]=v[i+j];
    indexedQuads+=n/4;
    return scene ? drawScene(state,data,count,nullptr) : draw(state,data,count);
}
} // namespace barony::gpu

namespace barony::gpu::mesh {
Stats stats(){return {};}
Result draw(const State& state,const Source& src,const Transform& transform,bool scene) {
    auto& out=record::model;
    if(!out.enabled) return Result::Fallback;
    out.state=state;
    ++out.calls;
    out.scene=scene;
    out.transform=transform;
    out.revision=src.revision;
    out.vertices.resize(src.count);
    src.pack(src.data,0,src.count,out.vertices.data());
    return Result::Drawn;
}
}
