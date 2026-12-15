#include "render.hpp"
#include "world_cover.hpp"
#include <utility>

namespace barony::render {
Context ctx;
void Texture::setCoverage(int x,int y,int width,int height,const uint8_t *src) {
    const size_t pitch=alphaPitch();
    for(int row=0;row<height;++row) for(int col=0;col<width;++col) {
        const bool visible=src[4*(row*width+col)+3]!=0;
        if(alpha.empty()) {
            if(visible) continue;
            alpha.assign(pitch*h,255);
        }
        const unsigned bit=1u<<((x+col)%8);
        auto& bits=alpha[(y+row)*pitch+(x+col)/8];
        if(visible) bits|=bit;
        else bits&=~bit;
    }
}
bool syncTexture(Texture& t) {
    if(!t.dirty) return t.device!=0;
    if(t.rgba.empty()) return false;
    auto handle=upload(t.w,t.h,t.rgba.data(),t.w*4);
    if(!handle) return false;
    if(t.device) release(t.device);
    t.device=handle;
    t.setCoverage(0,0,t.w,t.h,t.rgba.data());
    t.dirty=false;
    return true;
}
void destroy() {
    ++corners::contextEpoch;
    corners::sampledLightmap=nullptr;
    for(auto& entry:ctx.textures) if(entry.second.device) release(entry.second.device);
    ctx=Context{};
    cover::world.reset();
    for(auto& f:roof::layer.cache) f.version=0;
}
static Texture* active() { return findTexture(ctx.units[ctx.unit]); }
static void toggle(GLenum cap,bool on) {
    switch(cap) {
    case GL_BLEND: ctx.state.blend=on; break;
    case GL_SCISSOR_TEST: ctx.state.scissorEnabled=on; break;
    case GL_CULL_FACE: ctx.state.cullBack=on; break;
    case GL_DEPTH_TEST: ctx.state.depthTest=on; break;
    case GL_LINE_SMOOTH: ctx.smoothLines=on; break;
    default: fail(GL_INVALID_ENUM);
    }
}
static GLuint buffer(GLenum type) {
    if(type==GL_PIXEL_PACK_BUFFER) return ctx.pack;
    if(type==GL_ARRAY_BUFFER) return ctx.vbo;
    fail(GL_INVALID_ENUM);
    return 0;
}
static Texture* attachment(unsigned fbo) {
    const auto it=ctx.colors.find(fbo);
    return it==ctx.colors.end()?nullptr:findTexture(it->second);
}
static void bindDraw(unsigned fbo) {
    cover::world.reset();
    ctx.draw=fbo;
    auto* t=attachment(fbo);
    if((t || !fbo) && !bindTarget(t?t->device:0)) fail(GL_INVALID_OPERATION);
}
}
using namespace barony::render;
extern "C" {
GLenum glGetError() { return std::exchange(ctx.error,GL_NO_ERROR); }
const GLubyte* glGetString(GLenum name) {
    const char* s="";
    switch(name) {
    case GL_VENDOR:s="PSL1GHT";break;
    case GL_RENDERER:s="RSX";break;
    case GL_VERSION:s="Barony native PS3";break;
    default:fail(GL_INVALID_ENUM);
    }
    return reinterpret_cast<const GLubyte*>(s);
}
void glGetIntegerv(GLenum key,GLint* dst) {
    if(!dst) {fail(GL_INVALID_VALUE);return;}
    if(key==GL_VIEWPORT){
        const Rect r=ctx.viewport;
        dst[0]=r.x; dst[1]=r.y; dst[2]=r.w; dst[3]=r.h;
    } else if(key==GL_MAX_TEXTURE_SIZE) *dst=4096;
    else fail(GL_INVALID_ENUM);
}
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    if(w<0||h<0) fail(GL_INVALID_VALUE);
    else ctx.viewport={x,y,w,h};
}
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    if(w<0||h<0) fail(GL_INVALID_VALUE);
    else ctx.scissor={x,y,w,h};
}
void glEnable(GLenum cap){toggle(cap,true);}
void glDisable(GLenum cap){toggle(cap,false);}
void glCullFace(GLenum face){if(face!=GL_BACK) fail(GL_INVALID_ENUM);}
void glFrontFace(GLenum face){
    if(face==GL_CW || face==GL_CCW) ctx.state.frontCW=face==GL_CW;
    else fail(GL_INVALID_ENUM);
}
void glColorMask(GLboolean r,GLboolean g,GLboolean b,GLboolean a) {
    if(!r || !g || !b || !a) fail(GL_INVALID_OPERATION);
}
void glDepthMask(GLboolean on){ctx.state.depthWrite=on;}
void glDepthRange(GLdouble z0,GLdouble z1){
    ctx.state.nearDepth=std::clamp(z0,0.,1.);
    ctx.state.farDepth=std::clamp(z1,0.,1.);
}
void glBlendFuncSeparate(GLenum s,GLenum d,GLenum sa,GLenum da) {
    if(s!=GL_SRC_ALPHA || d!=GL_ONE_MINUS_SRC_ALPHA) fail(GL_INVALID_ENUM);
    else if(sa==GL_ONE && da==GL_ONE_MINUS_SRC_ALPHA) ctx.state.alphaBlend=AlphaBlend::SourceOver;
    else if(sa==GL_SRC_ALPHA && da==GL_ONE) ctx.state.alphaBlend=AlphaBlend::Additive;
    else if(sa==s && da==d) ctx.state.alphaBlend=AlphaBlend::SourceAlpha;
    else fail(GL_INVALID_ENUM);
}
void glBlendFunc(GLenum s,GLenum d){glBlendFuncSeparate(s,d,s,d);}
void glPixelStorei(GLenum key,GLint size) {
    if(key!=GL_UNPACK_ALIGNMENT || (size!=1 && size!=2 && size!=4)) fail(GL_INVALID_VALUE);
    else ctx.alignment=size; // all accepted pixel formats are multiples of four bytes
}
void glClearColor(GLfloat r,GLfloat g,GLfloat b,GLfloat a){
    ctx.clearColor=(channel(a)<<24)|(channel(r)<<16)|(channel(g)<<8)|channel(b);
}
void glClear(GLbitfield bits) {
    if(bits&GL_DEPTH_BUFFER_BIT) cover::world.reset();
    if(bits&~(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT)) {fail(GL_INVALID_VALUE);return;}
    if(!clear(currentState(),ctx.clearColor,bits&GL_COLOR_BUFFER_BIT,bits&GL_DEPTH_BUFFER_BIT))
        fail(GL_INVALID_OPERATION);
}

void glGenBuffers(GLsizei n,GLuint* ids){names(n,ids);}
void glGenTextures(GLsizei n,GLuint* ids){names(n,ids);}
void glGenVertexArrays(GLsizei n,GLuint* ids){names(n,ids);}
void glGenFramebuffers(GLsizei n,GLuint* ids){names(n,ids);}
void glBindVertexArray(GLuint id){ctx.array=id;}
void glBindBuffer(GLenum type,GLuint id){
    if(type==GL_ARRAY_BUFFER) ctx.vbo=id;
    else if(type==GL_PIXEL_PACK_BUFFER) ctx.pack=id;
    else fail(GL_INVALID_ENUM);
}
void glBufferData(GLenum type,GLsizeiptr size,const void* src,GLenum){
    auto id=buffer(type);
    if(!id||size<0) {fail(GL_INVALID_VALUE);return;}
    auto& data=ctx.buffers[id];
    auto& bytes=data.bytes;
    bytes.resize(size);
    if(src && size) std::memcpy(bytes.data(),src,size);
    data.version=++ctx.bufferVersion;
}
void* glMapBuffer(GLenum type,GLenum access) {
    unsigned id=buffer(type);
    if(!id || access!=GL_READ_ONLY) {fail(GL_INVALID_OPERATION);return nullptr;}
    return ctx.buffers[id].bytes.data();
}
GLboolean glUnmapBuffer(GLenum type){return buffer(type)!=0;}
void glDeleteBuffers(GLsizei n,const GLuint* ids){
    for(int i=0;i<n;++i) {
        if(ctx.vbo==ids[i]) ctx.vbo=0;
        if(ctx.pack==ids[i]) ctx.pack=0;
        ctx.buffers.erase(ids[i]);
    }
}
void glDeleteVertexArrays(GLsizei n,const GLuint* ids){
    for(int i=0;i<n;++i){
        ctx.arrays.erase(ids[i]);
        if(ctx.array==ids[i]) ctx.array=0;
    }
}
void glVertexAttribPointer(GLuint i,GLint count,GLenum type,GLboolean normalized,GLsizei stride,const void* addr){
    if(i>=3 || count<1 || count>4 || type!=GL_FLOAT || normalized || stride || addr || !ctx.vbo){
        fail(GL_INVALID_OPERATION);return;
    }
    auto& a=ctx.arrays[ctx.array].attrib[i];
    a.buffer=ctx.vbo; a.components=count;
}
void glEnableVertexAttribArray(GLuint i){
    if(i>=3) fail(GL_INVALID_VALUE);
    else ctx.arrays[ctx.array].attrib[i].enabled=true;
}
void glDisableVertexAttribArray(GLuint i){
    if(i>=3) fail(GL_INVALID_VALUE);
    else ctx.arrays[ctx.array].attrib[i].enabled=false;
}

void glActiveTexture(GLenum unit) {
    if(unit<GL_TEXTURE0 || unit>=GL_TEXTURE0+8) fail(GL_INVALID_ENUM);
    else ctx.unit=unit-GL_TEXTURE0;
}
void glBindTexture(GLenum type,GLuint id){
    if(type!=GL_TEXTURE_2D){fail(GL_INVALID_ENUM);return;}
    ctx.units[ctx.unit]=id;
    if(id) ctx.textures.try_emplace(id);
}
void glDeleteTextures(GLsizei n,const GLuint* ids) {
    for(int i=0;i<n;++i) {
        auto* t=findTexture(ids[i]);
        if(!t) continue;
        corners::forgetLightmap(t->light.data());
        if(t->device) release(t->device);
        for(auto& id:ctx.units) if(id==ids[i]) id=0;
        ctx.textures.erase(ids[i]);
    }
}
void glTexParameteri(GLenum type,GLenum key,GLint val) {
    Texture* t=active();
    if(type!=GL_TEXTURE_2D || !t){fail(GL_INVALID_OPERATION);return;}
    if(key==GL_TEXTURE_MIN_FILTER||key==GL_TEXTURE_MAG_FILTER) {
        if(val==GL_NEAREST||val==GL_LINEAR) t->linear=val==GL_LINEAR;
        else fail(GL_INVALID_ENUM);
    } else if(key==GL_TEXTURE_WRAP_S||key==GL_TEXTURE_WRAP_T){
        if(val==GL_CLAMP_TO_EDGE||val==GL_REPEAT) t->repeat=val==GL_REPEAT;
        else fail(GL_INVALID_ENUM);
    } else fail(GL_INVALID_ENUM);
}
void glTexImage2D(GLenum type,GLint level,GLint internal,GLsizei w,GLsizei h,GLint border,
                  GLenum format,GLenum kind,const void* data){
    Texture* t=active();
    if(type!=GL_TEXTURE_2D||!t||level||border){fail(GL_INVALID_OPERATION);return;}
    if(w<1||h<1||w>4096||h>4096){fail(GL_INVALID_VALUE);return;}
    if(data && internal==GL_RGBA32F && format==GL_RGBA && kind==GL_FLOAT &&
       w==t->w && h==t->h && t->light.size()==size_t(w)*h*4) {
        // Preserve the exact FP32 copy for world lighting. The byte
        // texture is only needed for the first visible voxel draw.
        const size_t size=t->light.size()*sizeof(float);
        if(!std::memcmp(t->light.data(),data,size)) return;
        corners::forgetLightmap(t->light.data());
        if(t->device) { release(t->device); t->device=0; }
        std::memcpy(t->light.data(),data,size);
        return;
    }
    corners::forgetLightmap(t->light.data());
    if(t->device) release(t->device);
    const bool linear=t->linear, repeat=t->repeat;
    *t=Texture{};
    t->linear=linear; t->repeat=repeat; t->w=w; t->h=h;
    const size_t bytes=size_t(w)*h*4;
    if(internal==GL_DEPTH32F_STENCIL8 && format==GL_DEPTH_STENCIL && !data){
        t->depth=true; // native depth is attached to the color allocation
    } else if(internal==GL_RGBA16F && format==GL_RGBA && !data){
        t->target=true;
        t->device=createTarget(w,h);
        if(!t->device) fail(GL_OUT_OF_MEMORY);
    } else if(internal==GL_RGBA32F && format==GL_RGBA && kind==GL_FLOAT){
        t->light.resize(bytes);
        if(data) std::memcpy(t->light.data(),data,bytes*sizeof(float));
    } else if(format==GL_RGBA && kind==GL_UNSIGNED_BYTE){
        t->rgba.resize(bytes);
        if(data) std::memcpy(t->rgba.data(),data,bytes);
        t->dirty=true;
    } else fail(GL_INVALID_ENUM);
}
void glTexSubImage2D(GLenum type,GLint level,GLint x,GLint y,GLsizei w,GLsizei h,
                     GLenum format,GLenum kind,const void* data){
    Texture* t=active();
    if(type!=GL_TEXTURE_2D||!t||level||!data||format!=GL_RGBA||kind!=GL_UNSIGNED_BYTE||
       x<0||y<0||w<0||h<0||w>t->w-x||h>t->h-y||t->depth||t->target||!t->light.empty()){
        fail(GL_INVALID_VALUE);return;
    }
    if(!w||!h) return;
    if(t->rgba.empty()) {
        // The first draw can discard the full RGBA shadow. Update the GPU
        // subrectangle in place, then change only the affected coverage bits.
        const auto* pixels=static_cast<const uint8_t*>(data);
        if(!t->device || !barony::gpu::update(t->device,{x,y,w,h},pixels,w*4)) {
            fail(GL_INVALID_OPERATION); return;
        }
        t->setCoverage(x,y,w,h,pixels);
        return;
    }
    for(int row=0;row<h;row++) std::memcpy(&t->rgba[((row+y)*t->w+x)*4],
        static_cast<const uint8_t*>(data)+row*w*4,w*4);
    t->dirty=true;
}
void glBindFramebuffer(GLenum type,GLuint id) {
    if(type==GL_FRAMEBUFFER || type==GL_DRAW_FRAMEBUFFER) bindDraw(id);
    if(type==GL_FRAMEBUFFER || type==GL_READ_FRAMEBUFFER) ctx.read=id;
    else if(type!=GL_DRAW_FRAMEBUFFER) fail(GL_INVALID_ENUM);
}
void glDeleteFramebuffers(GLsizei n,const GLuint* ids) {
    for(int i=0;i<n;++i) {
        if(ctx.draw==ids[i]) bindDraw(0);
        if(ctx.read==ids[i]) ctx.read=0;
        ctx.colors.erase(ids[i]);
    }
}
void glFramebufferTexture2D(GLenum type,GLenum where,GLenum target,GLuint id,GLint level){
    auto* t=findTexture(id);
    if(!t||!ctx.draw||type!=GL_FRAMEBUFFER||target!=GL_TEXTURE_2D||level){
        fail(GL_INVALID_OPERATION);return;
    }
    if(where==GL_COLOR_ATTACHMENT0 && t->target && t->device){
        ctx.colors[ctx.draw]=id;
        bindDraw(ctx.draw);
    } else if(where==GL_DEPTH_ATTACHMENT && t->depth){
        auto* color=attachment(ctx.draw);
        if(!color||color->w!=t->w||color->h!=t->h) fail(GL_INVALID_OPERATION);
    } else fail(GL_INVALID_OPERATION);
}
void glDrawBuffers(GLsizei n,const GLenum* modes) {
    if(n!=1 || !modes || modes[0]!=GL_COLOR_ATTACHMENT0 || !attachment(ctx.draw)) fail(GL_INVALID_OPERATION);
}
void glReadBuffer(GLenum mode){
    if(mode!=GL_COLOR_ATTACHMENT0 || !attachment(ctx.read)) fail(GL_INVALID_OPERATION);
}
// Encode a normalized color channel in IEEE binary16 for the game's PBO API.
static uint16_t halfByte(uint8_t x) {
    if(!x) return 0;
    float f=x/255.f;
    uint32_t bits;
    std::memcpy(&bits,&f,4);
    return uint16_t(((bits+4096)>>13)-(112<<10));
}
void glReadPixels(GLint x,GLint y,GLsizei w,GLsizei h,GLenum fmt,GLenum kind,void* ptr) {
    Texture* t=attachment(ctx.read);
    const int tw=t?t->w:width(), th=t?t->h:height();
    if((ctx.read&&!t)||x<0||y<0||w<1||h<1||w>tw-x||h>th-y||
       (fmt!=GL_RGBA&&fmt!=GL_BGRA)||(kind!=GL_UNSIGNED_BYTE&&kind!=GL_HALF_FLOAT)){
        fail(GL_INVALID_VALUE);return;
    }
    if(ctx.pack) {
        auto& data=ctx.buffers[ctx.pack];
        auto& buffer=data.bytes;
        const size_t offset=reinterpret_cast<uintptr_t>(ptr);
        if(offset>buffer.size() || size_t(w)*h*(kind==GL_HALF_FLOAT?8:4)>buffer.size()-offset) {
            fail(GL_INVALID_OPERATION);return;
        }
        data.version=++ctx.bufferVersion;
        ptr=buffer.data()+offset;
    }
    if(!ptr){fail(GL_INVALID_VALUE);return;}
    Bytes tmp(size_t(w)*h*4);
    if(!readTargetPixels(t?t->device:0,{x,th-y-h,w,h},tmp.data(),w*4)){
        fail(GL_INVALID_OPERATION);return;
    }
    for(int row=0;row<h;++row){
        uint8_t* src=tmp.data()+(h-1-row)*w*4;
        if(fmt==GL_BGRA) for(int i=0;i<w*4;i+=4) std::swap(src[i],src[i+2]);
        if(kind==GL_HALF_FLOAT) {
            for(int i=0;i<w*4;++i){
                const auto half=halfByte(src[i]);
                std::memcpy(static_cast<uint8_t*>(ptr)+2*(row*w*4+i),&half,2);
            }
        } else std::memcpy(static_cast<uint8_t*>(ptr)+row*w*4,src,w*4);
    }
}
} // extern C
