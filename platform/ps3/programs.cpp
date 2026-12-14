#include "render.hpp"

namespace br = barony::render;
namespace {
using br::Pipeline;
using br::Program;
using br::ctx;
using br::fail;

struct Entry { const char* name; Pipeline kind; };
// Match the exact Shader::init names in draw.cpp, Image.cpp and drawminimap.cpp.
// These programs are precompiled for RSX. No runtime GLSL compiler is used.
constexpr Entry programs[]={
    {"framebuffer",Pipeline::Frame},{"hdr framebuffer",Pipeline::Frame},
    {"2D image shader",Pipeline::Image},{"minimap shader",Pipeline::Minimap},
    {"line shader",Pipeline::Line},{"gear shader",Pipeline::Arc},
    {"skyShader",Pipeline::Sky},{"worldDarkShader",Pipeline::Occluder},
    {"worldShader",Pipeline::World},{"worldDitheredShader",Pipeline::World},
    {"spriteShader",Pipeline::Sprite},{"spriteDitheredShader",Pipeline::Sprite},
    {"spriteBrightShader",Pipeline::Sprite},{"spriteUIShader",Pipeline::Sprite},
    {"voxelShader",Pipeline::Voxel},
    {"voxelBrightShader",Pipeline::Voxel},{"voxelDitheredShader",Pipeline::Voxel},
    {"voxelBrightDitheredShader",Pipeline::Voxel}
};
constexpr const char* fields[]={
    "uProj","uView","uModel","uSection","uColorRemap","uMatrix0","uMatrix1",
    "uColor","uLightFactor","uLightColor","uColorAdd","uCameraPos","uFogColor",
    "uFogDistance","uMapDims","uDitherAmount","uScroll","uBrightness","uGamma",
    "uExposure","uTexture","uTextures","uLightmap","uTexturemap","uAngle1",
    "uAngle2","uRadius1","uRadius2","uInnerColor","uOuterColor","uTicks"
};
static_assert(sizeof(fields)/sizeof(fields[0])==br::Count);

// Locations are identical across all precompiled programs. Use the first
// few characters to narrow the candidates without allocating std::strings.
constexpr unsigned bucket(const char* name) {
    unsigned h=0;
    for(unsigned i=0;i<5 && name[i];++i) h=h*33u+unsigned(name[i]);
    return h%64;
}
struct Locations {
    int heads[64]{}, next[br::Count]{};
    constexpr Locations() {
        for(int i=0;i<br::Count;++i) {
            auto& first=heads[bucket(fields[i])];
            next[i]=first;
            first=i+1;
        }
    }
};
constexpr Locations locations{};

void setField(GLint index,int count,const float* v,int length) {
    if(index==-1) return;
    if(!ctx.bound || index<0 || index>=br::Count || !v || count!=1) {
        fail(GL_INVALID_OPERATION);
        return;
    }
    auto& value=ctx.bound->u[index];
    std::copy_n(v,length,value.v);
    if(index==br::Brightness && length==1){
        value[1]=value[2]=v[0];
        value[3]=1.f;
    }
}
}

void Shader::init(const char* id) {
    if(program || !id) return;
    for(const auto& entry : programs) if(std::strcmp(entry.name,id)==0) {
        name=id;
        program=ctx.next++;
        auto& p=ctx.programs[program];
        p.kind=entry.kind;
        p.bright=std::strstr(id,"Bright")!=nullptr || std::strcmp(id,"spriteUIShader")==0;
        p.dithered=std::strstr(id,"Dithered")!=nullptr;
        return;
    }
    fail(GL_INVALID_OPERATION);
}
void Shader::destroy() {
    if(program==ctx.program) unbind();
    ctx.programs.erase(program);
    program=0;
    uniforms.clear();
}
bool Shader::compile(const char* source,size_t size,Type type) {
    if(!program || !source || !size) return false;
    auto& p=ctx.programs.at(program);
    if(type==Type::Geometry && p.kind!=Pipeline::Arc) return false;
    p.stages |= 1u<<unsigned(type);
    return true;
}
void Shader::bindAttribLocation(const char* attrib,int location) {
    if(!program || location<0 || location>=3) {fail(GL_INVALID_VALUE);return;}
    auto& p=ctx.programs.at(program);
    if(!std::strcmp(attrib,"iPosition")) p.attributes[0]=location;
    else if(!std::strcmp(attrib,"iTexCoord")) p.attributes[1]=location;
    else if(!std::strcmp(attrib,"iColor")) p.attributes[2]=location;
    else if(std::strcmp(attrib,"iNormal")) fail(GL_INVALID_OPERATION);
}
bool Shader::link() {
    if(!program) return false;
    auto& p=ctx.programs.at(program);
    p.linked=p.stages==(p.kind==Pipeline::Arc ? 7 : 5) && p.attributes[0]==0;
    return p.linked;
}
bool Shader::bind(){
    if(program && ctx.program==program && ctx.bound && ctx.bound->linked) return true;
    auto it=ctx.programs.find(program);
    if(!program || it==ctx.programs.end() || !it->second.linked){unbind();return false;}
    ctx.program=program;
    ctx.bound=&it->second;
    return true;
}
void Shader::unbind(){ctx.program=0;ctx.bound=nullptr;}
int Shader::uniform(const char* key) {
    if(!key) return -1;
    for(int n=locations.heads[bucket(key)];n;n=locations.next[n-1])
        if(!std::strcmp(key,fields[n-1])) return n-1;
    return -1;
}

extern "C" {
void glUniform1f(GLint i,GLfloat f){setField(i,1,&f,1);}
void glUniform1i(GLint i,GLint n){float f=n;setField(i,1,&f,1);}
void glUniform2fv(GLint i,GLsizei n,const GLfloat* v){setField(i,n,v,2);}
void glUniform4fv(GLint i,GLsizei n,const GLfloat* v){setField(i,n,v,4);}
void glUniformMatrix4fv(GLint i,GLsizei n,GLboolean trans,const GLfloat* v){
    if(trans){fail(GL_INVALID_VALUE);return;}
    setField(i,n,v,16);
}
}
