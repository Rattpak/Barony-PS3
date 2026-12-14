#pragma once
// Private to the Barony renderer bridge. Only the GL subset used by the game
// is translated. No desktop GL implementation or context is linked.
#define GL_GLEXT_PROTOTYPES
#include <SDL_opengl.h>
#include "gpu/gpu.hpp"
#include "world_corners.hpp"
#include "src/shader.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace barony::render {
using namespace barony::gpu;
using Bytes=std::vector<unsigned char>;
enum class Pipeline {
    Image, Minimap, Frame, World, Occluder, Sky, Voxel, Sprite, Arc, Line
};
enum Uniform {
    Proj, View, Model, Section, Remap, Matrix0, Matrix1,
    Color, Factor, Light, Add, Camera, FogColor, FogDistance, MapDims, Dither,
    Scroll, Brightness, Gamma, Exposure, Tex, Textures, Lightmap, Texturemap,
    Angle1, Angle2, Radius1, Radius2, Inner, Outer, Ticks, Count
};
struct Values {
    float v[16]{};
    float& operator[](size_t i){return v[i];}
    float operator[](size_t i) const {return v[i];}
};
struct Program {
    Pipeline kind{};
    bool bright=false, dithered=false, linked=false;
    uint8_t stages=0;
    std::array<int,3> attributes{{-1,-1,-1}};
    Values u[Count]{};
    Program(){
        for(auto i : {Proj,View,Model,Section,Remap,Matrix0,Matrix1})
            for(int c=0;c<4;c++) u[i][c*5]=1;
        for(auto i : {Color,Factor,Brightness}) for(int c=0;c<4;c++) u[i][c]=1;
    }
};
struct Texture {
    int w=0,h=0;
    bool target=false, depth=false, dirty=false, linear=false, repeat=true;
    uint32_t device=0;
    Bytes rgba, alpha;
    std::vector<float> light;
    // Preserve nearest-filter sprite coverage across UI and world uploads.
    // Empty after upload means every pixel is visible.
    size_t alphaPitch() const { return (w+7)/8; }
    void setCoverage(int x,int y,int width,int height,const uint8_t *src);
};
struct Attribute {
    unsigned buffer=0;
    int components=0;
    bool enabled=false;
};
struct Array { Attribute attrib[3]; corners::Plan plan; };
struct Buffer { Bytes bytes; uint64_t version=0; };
struct Context {
    State state{};
    Rect viewport{}, scissor{};
    GLenum error=GL_NO_ERROR;
    uint32_t clearColor=0;
    unsigned program=0, next=1, array=0, vbo=0, pack=0, unit=0, draw=0, read=0;
    unsigned units[8]{};
    int alignment=4;
    bool smoothLines=false;
    std::unordered_map<unsigned,Program> programs;
    Program* bound=nullptr; // stable across rehash, cleared before erasing
    std::unordered_map<unsigned,Texture> textures;
    uint64_t bufferVersion=0;
    std::unordered_map<unsigned,Buffer> buffers;
    std::unordered_map<unsigned,Array> arrays;
    std::unordered_map<unsigned,unsigned> colors;
};
extern Context ctx;
inline void fail(GLenum reason) {
    if(ctx.error==GL_NO_ERROR) ctx.error=reason;
}
inline void names(int count, GLuint* ids) {
    if(count<0 || (count && !ids)){fail(GL_INVALID_VALUE);return;}
    for(int i=0;i<count;i++) ids[i]=ctx.next++;
}
inline unsigned channel(float x){return unsigned(std::clamp(x,0.f,1.f)*255.f+.5f);}
inline Rect deviceRect(Rect r,int height){return {r.x,height-r.y-r.h,r.w,r.h};}
inline State currentState(){
    State state=ctx.state;
    state.viewport=deviceRect(ctx.viewport,targetHeight());
    state.scissor=deviceRect(ctx.scissor,targetHeight());
    return state;
}
inline Texture* findTexture(unsigned id) {
    auto it=ctx.textures.find(id);
    return it==ctx.textures.end()?nullptr:&it->second;
}
bool syncTexture(Texture& t);
void destroy();
}
