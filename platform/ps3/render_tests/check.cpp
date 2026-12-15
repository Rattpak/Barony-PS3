#include "record.hpp"
#include "../render.hpp"
#include "../draw_backend.hpp"
#include "../light_step.hpp"
#include "../gui_targets.hpp"
#include "../display_route.hpp"
#include "../gpu/surface_size.hpp"
#include "../tiles/atlas.hpp"
#include "src/engine/voxel_mesh.hpp"
#include <limits>
#ifdef BARONY_TEST_WORLD_MASK
#include "world_mock.hpp"
#endif
#ifdef BARONY_TEST_WORLD_CHUNKS
#include "../world_corners.hpp"
#include "../world_cover.hpp"
#include "../metrics/scene_check.hpp"
#include <cassert>
#include <chrono>
#endif
#ifdef BARONY_PS3_DEBUG_PROFILE
#include <string>
#include "../render_spinner.hpp"
namespace barony::platform {
std::string message;
void log(const char *s){message=s;}
}
#endif

namespace {
namespace gpu = barony::gpu;
namespace render = barony::render;
namespace pick = barony::picking;
namespace voxel = barony::voxels;
using record::last;
using Color = std::array<float,4>;
using Mat = std::array<float,16>;
constexpr Mat identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
constexpr Color white{1,1,1,1};
const std::vector<float> square{-1,-1,0, 1,-1,0, 1,1,0, -1,-1,0, 1,1,0, -1,1,0};
const std::vector<float> uv{0,1, 1,1, 1,0, 0,1, 1,0, 0,0};
constexpr uint8_t pixels[]{10,20,30,255, 40,50,60,0, 70,80,90,1, 100,110,120,128};
unsigned differences=0;
bool close(float a,float b) { return std::fabs(a-b)<.00001f; }
void compare(const char *name,float actual,float expected)
{
    if (!close(actual,expected)) {
        ++differences;
        std::printf("DIFFERENCE %s observed=%.6f expected=%.6f\n",name,actual,expected);
    }
}
void checkError(GLenum expected=GL_NO_ERROR)
{
    GLenum got = glGetError();
    if (got!=expected) std::fprintf(stderr,"GL error %x expected %x\n",got,expected);
    CHECK(got==expected && glGetError()==GL_NO_ERROR);
}
Shader shader(const char *name)
{
    Shader p;
    p.init(name);
    CHECK(p.isInitialized());
    CHECK(p.compile("v",1,Shader::Type::Vertex) && !p.link());
    if (!std::strcmp(name,"gear shader"))
        CHECK(p.compile("g",1,Shader::Type::Geometry));
    CHECK(p.compile("f",1,Shader::Type::Fragment));
    p.bindAttribLocation("iPosition",0);
    if (std::strstr(name,"voxel")) {
        p.bindAttribLocation("iColor",1);
        p.bindAttribLocation("iNormal",2);
    } else if (std::strstr(name,"framebuffer") || std::strstr(name,"image")) {
        p.bindAttribLocation("iTexCoord",1);
    } else if (std::strstr(name,"world") || std::strstr(name,"sprite") ||
               !std::strcmp(name,"skyShader")) {
        p.bindAttribLocation("iTexCoord",1);
        p.bindAttribLocation("iColor",2);
    }
    CHECK(p.link() && p.bind());
    checkError();
    return p;
}
void color(Shader &p,const char *key,Color value)
{
    int loc=p.uniform(key);
    CHECK(loc>=0);
    glUniform4fv(loc,1,value.data());
}
void matrix(Shader &p,const char *key,Mat value)
{
    int loc=p.uniform(key);
    CHECK(loc>=0);
    glUniformMatrix4fv(loc,1,GL_FALSE,value.data());
}
void uid(Shader &p,uint32_t id)
{
    Color c;
    for(unsigned i=0; i<4; ++i) c[i]=(id>>(8*i)&255)/255.f;
    color(p,"uLightFactor",{});
    color(p,"uLightColor",{});
    color(p,"uColorAdd",c);
}
void attr(unsigned loc,int n,const std::vector<float> &values)
{
    GLuint id;
    glGenBuffers(1,&id);
    glBindBuffer(GL_ARRAY_BUFFER,id);
    glBufferData(GL_ARRAY_BUFFER,values.size()*sizeof(float),values.data(),GL_STATIC_DRAW);
    glVertexAttribPointer(loc,n,GL_FLOAT,GL_FALSE,0,nullptr);
    glEnableVertexAttribArray(loc);
}
GLuint mesh(const std::vector<float> &position=square,const std::vector<float> &coords=uv)
{
    GLuint vao;
    glGenVertexArrays(1,&vao);
    glBindVertexArray(vao);
    attr(0,3,position);
    if (!coords.empty()) attr(1,2,coords);
    checkError();
    return vao;
}
GLuint texture(int unit=0)
{
    GLuint id;
    glGenTextures(1,&id);
    glActiveTexture(GL_TEXTURE0+unit);
    glBindTexture(GL_TEXTURE_2D,id);
    return id;
}
GLuint image(int unit=0)
{
    const auto id=texture(unit);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return id;
}
void submit(int count=6)
{
    glDrawArrays(GL_TRIANGLES,0,count);
    checkError();
}
void mainPass()
{
    render::DisplayRoute route;
    CHECK(!route.finish());
    CHECK(route.bind(true,1,false));
    // Restore from GUI or screenshot after a mid-frame gamma edit.
    CHECK(route.bind(true,.75,false));
    CHECK(route.finish() && !route.finish());
    CHECK(!route.bind(true,.75,false) && !route.bind(true,1,false));
    CHECK(!route.finish());
    CHECK(!route.bind(true,1,true) && !route.finish());
    CHECK(!route.bind(false,1,false) && !route.finish());
    CHECK(route.bind(true,1,false) && route.finish());
    std::puts("PASS main display route, nested GUI restores, gamma and diagnostic override");
}
void guiTargets()
{
    struct Target {
        unsigned fbo=0,allocations=0,releases=0;
        int w=0,h=0;
        void destroy(){CHECK(fbo); ++releases; fbo=0;}
        void init(int width,int height,int minFilter,int magFilter) {
            CHECK(minFilter==GL_LINEAR && magFilter==GL_NEAREST);
            if(fbo && width==w && height==h) return;
            if(fbo) destroy();
            fbo=++allocations;
            w=width;
            h=height;
        }
    } small,large;
    auto select=[&](bool down,bool up,int w=1280,int h=720) {
        return render::prepareGuiTarget(small,large,w,h,down,up,GL_LINEAR,GL_NEAREST);
    };
    CHECK(!select(false,false) && !small.allocations && !large.allocations);
    CHECK(select(false,true)==&large && large.w==3840 && large.h==2160);
    CHECK(select(false,true)==&large && large.allocations==1);
    CHECK(select(true,true)==&small && small.w==640 && small.h==360 && large.releases==1);
    CHECK(select(true,false,960,540)==&small && small.w==480 && small.h==270 && small.releases==1);
    CHECK(!select(false,false) && small.releases==2 && !small.fbo && !large.fbo);
    CHECK(!select(false,true,1920,1080) && large.allocations==1);
    constexpr auto up=gpu::detail::storage(3840,2160,true);
    constexpr auto down=gpu::detail::storage(640,360,true);
    CHECK(up.bytes==66355200 && down.bytes==1843200 && up.bytes+down.bytes==68198400);
    std::puts("PASS optional GUI target allocation, reuse, resize, release and 68198400-byte saving");
}
void programs()
{
    Shader probe;
    CHECK(probe.uniform(nullptr)==-1 && probe.uniform("")==-1 && probe.uniform("u")==-1);
    for(int i=0;i<render::Count;++i) {
        std::string key=render::uniforms::fields[i];
        CHECK(probe.uniform(key.c_str())==i);
        key[0]='x'; // same slot, different name
        CHECK(probe.uniform(key.c_str())==-1);
    }
    for (const auto *name : {"framebuffer","hdr framebuffer","2D image shader","minimap shader",
         "line shader","gear shader","skyShader","worldDarkShader","worldShader",
         "worldDitheredShader","spriteShader","spriteBrightShader","spriteDitheredShader",
         "spriteUIShader","voxelShader","voxelBrightShader","voxelDitheredShader",
         "voxelBrightDitheredShader"}) {
        auto p=shader(name);
        auto* bound=render::ctx.bound;
        CHECK(bound && bound==&render::ctx.programs.at(render::ctx.program));
        render::ctx.programs.rehash(64);
        CHECK(bound==render::ctx.bound && bound==&render::ctx.programs.at(render::ctx.program));
        CHECK(p.uniform("absent")==-1);
        glUniform1f(-1,.5f);
        p.destroy();
        CHECK(!render::ctx.bound);
        glDrawArrays(GL_TRIANGLES,0,3);
        checkError(GL_INVALID_OPERATION);
        CHECK(!p.bind());
        checkError();
    }
    Shader unknown;
    unknown.init("unknown pipeline");
    CHECK(!unknown.isInitialized());
    checkError(GL_INVALID_OPERATION);
    auto p=shader("minimap shader");
    glUniformMatrix4fv(p.uniform("uProj"),1,GL_TRUE,identity.data());
    checkError(GL_INVALID_VALUE);
    glDrawArrays(GL_TRIANGLES,-1,3);
    checkError(GL_INVALID_VALUE);
    mesh();
    glDrawArrays(GL_TRIANGLES,0,7);
    checkError(GL_INVALID_OPERATION);
    glDrawArrays(GL_TRIANGLES,0,0);
    CHECK(record::draws.empty());
    std::puts("PASS shader registration, link stages, uniforms and invalid ranges");
}

void framebuffer()
{
    // src/draw.cpp framebuffer::init, bindForWriting, bindForReading and unlock.
    const auto target=texture();
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,16,12,0,GL_RGBA,GL_HALF_FLOAT,nullptr);
    const auto depth=texture();
    glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH32F_STENCIL8,16,12,0,GL_DEPTH_STENCIL,
                 GL_FLOAT_32_UNSIGNED_INT_24_8_REV,nullptr);
    GLuint fbo;
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,depth,0);
    const GLenum attachment=GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1,&attachment);
    glReadBuffer(attachment);
    checkError();
    const auto handle=record::bound;
    CHECK(handle && gpu::targetWidth()==16 && gpu::targetHeight()==12);
    glViewport(2,3,8,6);
    glEnable(GL_SCISSOR_TEST);
    glScissor(1,2,4,3);
    glClearColor(1,.5f,0,1);
    glDepthMask(GL_FALSE);
    glClear(GL_DEPTH_BUFFER_BIT|GL_COLOR_BUFFER_BIT);
    CHECK(record::colorCleared && !record::depthCleared);
    CHECK(record::lastClear.viewport.y==3 && record::lastClear.scissor.y==7);
    CHECK(record::image(handle).at(1,7)[1]==128 && record::image(handle).at(1,6)[0]==0);
    glDepthMask(GL_TRUE);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    CHECK(!record::bound);
    uint8_t rgba[8]{};
    glReadPixels(1,1,1,2,GL_BGRA,GL_UNSIGNED_BYTE,rgba);
    checkError();
    CHECK(rgba[0]==0 && rgba[3]==0 && rgba[4]==0 && rgba[5]==128 && rgba[6]==255 && rgba[7]==255);
    GLuint pbo;
    glGenBuffers(1,&pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER,16,nullptr,GL_STREAM_READ);
    glReadPixels(1,1,1,2,GL_RGBA,GL_HALF_FLOAT,nullptr);
    const auto *mapped=static_cast<const uint16_t *>(glMapBuffer(GL_PIXEL_PACK_BUFFER,GL_READ_ONLY));
    CHECK(mapped && !mapped[0] && mapped[4]==0x3c00 && mapped[5]==0x3804 && mapped[7]==0x3c00);
    CHECK(glUnmapBuffer(GL_PIXEL_PACK_BUFFER));
    glReadPixels(1,1,1,2,GL_RGBA,GL_HALF_FLOAT,reinterpret_cast<void*>(1));
    checkError(GL_INVALID_OPERATION);
    glDeleteBuffers(1,&pbo);
    glBindTexture(GL_TEXTURE_2D,target);
    glViewport(0,0,1280,720);
    mesh();
    auto frame=shader("framebuffer");
    glUniform1f(frame.uniform("uBrightness"),.75f);
    submit();
    auto &d=last();
    CHECK(!d.target && d.state.texture==handle && !record::uploads);
    CHECK(d.vertices[0].v==0 && d.vertices[2].v==1);
    CHECK(d.vertices[0].r==.75f && d.vertices[0].b==.75f && d.vertices[0].a==1);
    auto hdr=shader("hdr framebuffer");
    color(hdr,"uBrightness",white);
    glUniform1f(hdr.uniform("uGamma"),.75f);
    glUniform1f(hdr.uniform("uExposure"),.5f);
    submit();
    // Desktop tone maps a white input before multiplying by brightness.
    compare("HDR white RGB",last().vertices[0].r,std::pow(1.f-std::exp(-.5f),1.f/.75f));
    glDeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&target);
    glDeleteTextures(1,&depth);
    CHECK(record::releases==1);
    std::puts("PASS framebuffer attachment, clear, BGRA, half PBO, row order and brightness");
}

void ui()
{
    auto p=shader("2D image shader");
    const auto id=image();
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glViewport(640,0,640,360);
    glScissor(650,80,100,70);
    glEnable(GL_BLEND);
    glEnable(GL_SCISSOR_TEST);
    glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    mesh();
    Mat view=identity, proj=identity, section=identity;
    view[12]=3; view[13]=1;
    proj[0]=.25f; proj[5]=.5f; proj[12]=-1;
    section[0]=.25f; section[5]=.5f; section[12]=.5f; section[13]=.125f;
    matrix(p,"uView",view); matrix(p,"uProj",proj); matrix(p,"uSection",section);
    color(p,"uColor",{1,.5f,.25f,.75f});
    record::failUpload=true;
    glDrawArrays(GL_TRIANGLES,0,6);
    checkError(GL_INVALID_OPERATION);
    CHECK(record::draws.empty());
    record::failUpload=false;
    submit();
    const auto &d=last();
    CHECK(d.state.scissorEnabled && d.state.scissor.y==570 && d.state.viewport.y==360);
    CHECK(d.state.blend && d.state.alphaBlend==gpu::AlphaBlend::SourceOver);
    CHECK(d.bias.empty());
    CHECK(!d.state.repeat && d.state.linear && record::uploads==1);
    CHECK(!std::memcmp(record::image(d.state.texture).bytes.data(),pixels,sizeof(pixels)));
    CHECK(d.vertices[0].x==-.5f && d.vertices[0].y==0 && d.vertices[2].y==1);
    CHECK(d.vertices[0].u==.5f && d.vertices[0].v==.625f && d.vertices[2].u==.75f);
    CHECK(d.vertices[2].g==.5f && d.vertices[2].b==.25f && d.vertices[2].a==.75f);
    glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_SRC_ALPHA,GL_ONE);
    glDrawArrays(GL_TRIANGLE_FAN,0,4);
    CHECK(last().state.alphaBlend==gpu::AlphaBlend::Additive && last().vertices.size()==6);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    submit();
    CHECK(last().state.alphaBlend==gpu::AlphaBlend::SourceAlpha && record::uploads==1);
    // Compare the PS3 rectangle path with the exact mesh and matrices in
    // Image::draw. Cover flipped render targets and partially cropped icons.
    mesh({0,-1,0, 1,-1,0, 1,0,0, 0,-1,0, 1,0,0, 0,0,0});
    for (bool target : {false,true}) {
        render::findTexture(id)->target=target;
        for (int i=0;i<40;++i) {
            gpu::Rect src{i,3,87-i,29}, dst{33-i,i-8,67,51+i};
            Mat v=identity, pr=identity, se=identity;
            v[0]=dst.w; v[5]=dst.h; v[12]=dst.x; v[13]=720-dst.y;
            pr[0]=2.f/1280; pr[5]=2.f/720; pr[12]=pr[13]=-1;
            se[0]=float(src.w)/137; se[5]=float(src.h)/73;
            se[12]=float(src.x)/137; se[13]=float(src.y)/73;
            matrix(p,"uView",v); matrix(p,"uProj",pr); matrix(p,"uSection",se);
            submit();
            const auto reference=last();
            CHECK(render::imageQuad(src,dst,137,73,1280,720));
            checkError();
            const auto& actual=last();
            CHECK(actual.vertices.size()==6 && actual.state.texture==reference.state.texture);
            CHECK(actual.state.scissor.y==reference.state.scissor.y && actual.state.linear);
            CHECK(actual.state.blend && !actual.state.repeat && !actual.state.alphaTest);
            CHECK(!std::memcmp(actual.vertices.data(),reference.vertices.data(),6*sizeof(gpu::Vertex)));
        }
    }
    render::findTexture(id)->target=false;
    CHECK(!render::imageQuad({},{},0,0,1280,720));
    glDeleteTextures(1,&id);
    CHECK(record::releases==1);
    auto map=shader("minimap shader");
    color(map,"uColor",{.125f,.5f,1,.75f});
    glDrawArrays(GL_TRIANGLE_FAN,0,5);
    CHECK(last().vertices.size()==9 && !last().state.texture && last().vertices[0].r==.125f);
    glDrawArrays(GL_LINE_LOOP,0,3);
    CHECK(last().vertices.size()==18 && !last().state.cullBack);
    std::puts("PASS UI projection, cropped image, sampler lifetime, split viewport, blends and minimap");
}
void lightClock()
{
    render::LightClock slow{}, fast{};
    float a=0,b=0;
    for (unsigned i=0; i<=50; ++i) {
        a+=(1-a)*fast.advance(i,50,4,60);
        CHECK(fast.advance(i,50,4,60)==0);
        if (i%5==0) b+=(1-b)*slow.advance(i,50,4,60);
    }
    CHECK(close(a,b) && b>.98f);
    CHECK(close(slow.advance(0,50,4,60),1-std::pow(1-4.f/60,1.2f)));
    CHECK(slow.advance(1,50,0,60)==0);
    CHECK(slow.advance(2,50,100,60)==1);
    std::puts("PASS elapsed light smoothing at 10 and 50 fps, repeated and reset ticks");
}
void world()
{
    namespace atlas=ps3::tiles;
    auto p=shader("worldShader");
    glUniform1i(p.uniform("uTextures"),2);
    glUniform1i(p.uniform("uLightmap"),1);
    const float dims[]{2,2};
    glUniform2fv(p.uniform("uMapDims"),1,dims);
    color(p,"uLightFactor",{.5f,1,1,1});
    texture(1);
    const float light[]{1,0,0,1, 0,1,0,1, 0,0,1,1, 1,1,1,1};
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,2,2,0,GL_RGBA,GL_FLOAT,light);
    image(2);
    glActiveTexture(GL_TEXTURE0);
    // The light texture maps world X,Z at 32 world units per tile.
    const int cells[]{1,2,3,4,5,6,7,8};
    CHECK(atlas::animations.add(1,cells,9));
    float u,v;
    atlas::encode(1,0,0,u,v);
    mesh({16,0,16, 32,10,32, 16,10,48},{u,v, u,v, u,v});
    attr(2,3,{.5f,1,1, 1,1,1, 1,1,.25f});
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CW);
    submit(3);
    CHECK(last().state.depthTest && last().state.cullBack && last().state.frontCW);
    CHECK(last().scene);
    CHECK(last().vertices[0].r==.25f && last().vertices[0].g==0);
    CHECK(last().vertices[1].r==.25f && last().vertices[1].g==.5f && last().vertices[1].b==.5f);
    CHECK(last().vertices[2].r==0 && last().vertices[2].b==.25f);
    CHECK(last().vertices[0].u==32.5f/1024 && last().vertices[0].v==.5f/512);
    atlas::selectFrame(7);
    submit(3);
    CHECK(last().vertices[0].u==256.5f/1024 && record::uploads==1);
    color(p,"uCameraPos",{16,0,0,1});
    color(p,"uFogColor",{.75f,0,1,.5f});
    glUniform1f(p.uniform("uFogDistance"),32);
    submit(3);
    CHECK(last().bias.size()==3 && last().bias[0].a==0);
    CHECK(last().scene);
    CHECK(close(last().vertices[0].r+last().bias[0].r,.375f) &&
          close(last().vertices[0].b+last().bias[0].b,.25f));
    // For a non-white texel, GLSL applies fog after texturing.
    const float texel=.25f;
    CHECK(close(texel*last().vertices[0].r + last().bias[0].r,texel*.25f*.75f + .75f*.25f));
    atlas::animations.clear();
    auto sky=shader("skyShader");
    glUniform1i(sky.uniform("uTexture"),2);
    Mat view=identity;
    view[12]=100; view[13]=50;
    matrix(sky,"uView",view);
    const float scroll[]{.25f,.5f};
    glUniform2fv(sky.uniform("uScroll"),1,scroll);
    mesh();
    attr(2,4,{1,1,1,1, 1,1,1,.3f, 1,1,1,.75f});
    submit(3);
    CHECK(last().vertices[0].x==-1 && last().vertices[0].y==-1);
    CHECK(last().vertices[0].u==.25f && last().vertices[1].u==1.5f);
    CHECK(!last().scene);
#ifdef BARONY_PS3_DEBUG_PROFILE
    render::profileLight(light,2,2,1,0,.25f);
    render::profileFrame(65,false);
    const auto& msg=barony::platform::message;
    CHECK(msg.find(" t=65 menu=0 w=3,9,")!=std::string::npos);
    CHECK(msg.find(" light=0,1000,0 peak=1000 factor=250")!=std::string::npos);
#endif
    std::puts("PASS world lightmap corners and interpolation, animation, fog factor and sky layers");
}

#include "voxel_clip.inc"

void voxels()
{
    struct Model {
        int sizex=1,sizey=1,sizez=1;
        uint8_t paletteIndex=0;
        const uint8_t *data=&paletteIndex;
        uint8_t palette[1][3]{{255,128,64}};
    } model;
    CHECK(voxel::store.reset(2) && voxel::store.put(1,model));
    voxel::store.finishBatch();
    const unsigned vao=voxel::modelVao(1);
    CHECK(voxel::lookup(vao).vertexCount()==36);
    glBindVertexArray(vao);
    auto p=shader("voxelBrightShader");
    Mat modelMatrix=identity, view=identity, proj=identity;
    modelMatrix[12]=4; view[12]=-3; proj[0]=.5f;
    matrix(p,"uModel",modelMatrix); matrix(p,"uView",view); matrix(p,"uProj",proj);
    // Rotate channels so the remap's order of multiplication is observable.
    matrix(p,"uColorRemap",{0,0,1,0, 1,0,0,0, 0,1,0,0, 0,0,0,1});
    color(p,"uLightColor",{1,1,.5f,1});
    color(p,"uLightFactor",{.5f,1,1,1});
    color(p,"uColorAdd",{.25f,0,.125f,0});
    glDepthRange(.1,.2);
    submit(36);
    CHECK(!last().scene);
    CHECK(last().vertices.size()==36 && !last().state.texture);
    CHECK(last().state.nearDepth==.1f && last().state.farDepth==.2f);
    for (unsigned i=0; i<36; i++) {
        auto v=last().vertices[i];
        CHECK(v.x==.25f || v.x==.75f);
        CHECK(close(v.r,.25f+64.f/255) && close(v.g,64.f/255) && v.b==.625f && v.a==1);
    }
    glDrawArrays(GL_TRIANGLES,0,39);
    checkError(GL_INVALID_OPERATION);
    auto& native=record::model;
    native.enabled=true;
    submit(36);
    CHECK(native.calls==1 && !native.scene && !native.state.texture);
    CHECK(native.state.nearDepth==.1f && native.state.farDepth==.2f);
    CHECK(native.vertices.size()==36 && record::draws.size()==1);
    const auto& rows=native.transform.rows;
    for (unsigned i=0; i<36; ++i) {
        const auto& a=native.vertices[i];
        const auto& b=last().vertices[i];
        const auto pos=[&](int n){
            return rows[n][0]*a.x+rows[n][1]*a.y+rows[n][2]*a.z+rows[n][3]*a.w;
        };
        const auto rgb=[&](int j){
            const float* row=rows[4+j];
            return (row[0]*a.r+row[1]*a.g+row[2]*a.b)*rows[9][j]+rows[12][j];
        };
        CHECK(close(pos(0),b.x) && close(pos(1),b.y) && close(pos(2),b.z) && close(pos(3),b.w));
        CHECK(close(rgb(0),b.r) && close(rgb(1),b.g) && close(rgb(2),b.b));
        CHECK(rows[9][3]==b.a);
    }
    const auto revision=native.revision;
    auto lit=shader("voxelDitheredShader");
    glUniform1f(lit.uniform("uDitherAmount"),1);
    glUniform1i(lit.uniform("uLightmap"),1);
    const float dims[]{2,1};
    glUniform2fv(lit.uniform("uMapDims"),1,dims);
    color(lit,"uLightColor",{.1f,.2f,.3f,0});
    color(lit,"uColorAdd",{-.25f,.1f,0,.6f});
    modelMatrix[12]=16;
    modelMatrix[14]=24;
    matrix(lit,"uModel",modelMatrix);
    const float map[]{1,0,.5f,1, 0,1,0,1};
    texture(1);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,2,1,0,GL_RGBA,GL_FLOAT,map);
    submit(36);
    CHECK(native.calls==1 && !record::uploads); // fully outside, no light upload
    Mat floorProjection=identity;
    floorProjection[0]=floorProjection[5]=floorProjection[10]=1.f/32;
    matrix(lit,"uProj",floorProjection);
    submit(36);
    CHECK(native.scene && native.calls==2 && native.state.linear && !native.state.repeat);
    CHECK(native.state.blend && native.revision==revision && record::uploads==1);
    CHECK(rows[7][0]==1.f/64 && rows[7][3]==.25f && rows[8][2]==1.f/32 && rows[8][3]==.75f);
    CHECK(rows[9][3]==.5f && rows[10][1]==.2f && rows[11][0]==-.25f && rows[11][3]==.3f);
    auto *texels=record::image(native.state.texture).at(0,0);
    CHECK(texels[0]==255 && texels[2]==128 && texels[5]==255);
    submit(36);
    CHECK(record::uploads==1 && native.calls==3);
    model.palette[0][1]=17;
    CHECK(voxel::store.put(1,model));
    submit(36);
    CHECK(native.revision!=revision && close(native.vertices[0].g,17.f/255));
    CHECK(p.bind());
    // Move the center of this generated unit cube to the origin for picking.
    modelMatrix=identity; modelMatrix[13]=-1;
    matrix(p,"uModel",modelMatrix); matrix(p,"uView",identity); matrix(p,"uProj",identity);
    glDepthRange(0,1);
    uid(p,0x80ff007fu);
    const pick::View screen{100,100,{0,0,100,100},100,100,{0,0,100,100}};
    pick::Sample sample(screen,{51,57},pick::Source::Pointer);
    render::setPickSample(&sample);
    submit(36);
#ifdef BARONY_PS3_DEBUG_PROFILE
    render::profilePick(71,screen.camera);
    const auto& msg=barony::platform::message;
    CHECK(msg.find("BNY_PICK n=1 t=71 view=0,0,100,100 at=51,57 uid="+std::to_string(0x80ff007fu)
                   +" error=0 us=")==0);
    CHECK(msg.find(" calls=1 vertices=36 rejected=0")!=std::string::npos);
#endif
    render::setPickSample(nullptr);
    CHECK(sample.uid()==0x80ff007fu && record::draws.size()==1);
    CHECK(native.calls==4);
    // Compare a packed draw with individual triangles through the general
    // path. Include reflected transforms, split views and a changing W.
    glEnable(GL_CULL_FACE);
    const pick::View split{1280,720,{640,360,640,360},1280,720,{640,360,640,360}};
    auto query=[&](int x,int y,bool packed) {
        pick::Sample s(split,{x,720-y},pick::Source::BaronyCall);
        render::setPickSample(&s);
        CHECK(render::pickingActive());
        if(packed) submit(36);
        else for (int i=0;i<36;i+=3) glDrawArrays(GL_TRIANGLES,i,3);
#ifdef BARONY_PS3_DEBUG_PROFILE
        render::profilePick(72,split.camera);
#endif
        render::setPickSample(nullptr);
        CHECK(!render::pickingActive() && s.error()==pick::Error::None);
        checkError();
        return s.uid();
    };
    uid(p,1558);
    for (unsigned i=0;i<12;++i) {
        glFrontFace(i&1 ? GL_CW : GL_CCW);
        Mat m=modelMatrix, perspective=identity, view=identity;
        m[0]=i&2 ? -1.f : 1.f;
        m[12]=.33f*float(int(i%5)-2);
        view[0]=view[5]=.8f; view[1]=.6f; view[4]=-.6f;
        perspective[11]=i&4 ? 2.5f : .2f;
        matrix(p,"uModel",m); matrix(p,"uView",view); matrix(p,"uProj",perspective);
        for(int y=360;y<720;y+=43) for(int x=640;x<1280;x+=71) {
            const auto packed=query(x,y,true);
#ifdef BARONY_PS3_DEBUG_PROFILE
            if(!i && y==360 && x==640) {
                CHECK(msg.find("BNY_PICK n=2 t=72 view=640,360,640,360 at=640,360 uid=0 ")==0);
                CHECK(msg.find(" calls=1 vertices=36 rejected=36")!=std::string::npos);
            }
#endif
            CHECK(packed==query(x,y,false));
        }
    }
    glFrontFace(GL_CCW);
    matrix(p,"uModel",modelMatrix); matrix(p,"uView",identity); matrix(p,"uProj",identity);
    CHECK(query(1200,540,true)==0);
    voxelClip(p,vao,modelMatrix);
    auto shifted=modelMatrix;
    shifted[12]=2;
    matrix(p,"uModel",shifted);
    const auto visible=native.calls;
    submit(36);
    CHECK(native.calls==visible);
    // Same model slot and quad count, larger width after replacement.
    const uint8_t expanded[]={0,0,0};
    model.sizex=3;
    model.data=expanded;
    CHECK(voxel::store.put(1,model) && voxel::lookup(vao).vertexCount()==36);
    submit(36);
    CHECK(native.calls==visible+1);
    matrix(p,"uModel",modelMatrix);
    CHECK(query(1200,540,true)==1558 && query(1200,540,false)==1558);
    std::puts("PASS packed voxel picks vs individual triangles in 1080 split-view cases and slot reload");
    std::puts("PASS packed RSX transforms vs streamed vertices, light UVs, dither and revision");
    CHECK(voxel::store.reset(0));
    std::puts("PASS tagged voxel geometry, remap, transforms, depth range, model UID and bounds");
}

void sprites()
{
    auto p=shader("spriteShader");
    auto occluder=shader("worldDarkShader");
    auto dither=shader("spriteDitheredShader");
    const auto actor=mesh();
    const auto wall=mesh({-1,-1,-.5f, 1,-1,-.5f, 1,1,-.5f,
                          -1,-1,-.5f, 1,1,-.5f, -1,1,-.5f},{});
    glBindVertexArray(actor);
    CHECK(p.bind());
    image();
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    glUniform1i(p.uniform("uTexture"),0);
    color(p,"uLightColor",{.5f,.5f,.5f,1});
    color(p,"uColorAdd",{.025f,0,0,0});
    submit();
    CHECK(last().state.alphaTest && last().vertices[0].a==1 && last().state.texture);
    const float texel=10.f/255;
    CHECK(last().bias.size()==6 && last().bias[0].a==0);
    CHECK(close(texel*last().vertices[0].r+last().bias[0].r,texel*.5f+.025f));

    const pick::View screen{100,100,{0,0,100,100},100,100,{0,0,100,100}};
    auto pickAt=[&](int x,int y,Shader& program,float z,bool block,uint32_t id) {
        pick::Sample sample(screen,{x,y},pick::Source::Pointer);
        render::setPickSample(&sample);
        if (block) {
            CHECK(occluder.bind());
            glBindVertexArray(wall);
            submit();
        }
        CHECK(program.bind());
        glBindVertexArray(actor);
        Mat model=identity; model[14]=z;
        matrix(program,"uModel",model);
        uid(program,id);
        submit();
        render::setPickSample(nullptr);
        CHECK(sample.error()==pick::Error::None);
        return sample.uid();
    };
    constexpr uint32_t id=0xa0b0c0d0u;
    CHECK(pickAt(21,21,p,0,false,id)==id);
    CHECK(pickAt(72,21,p,0,false,id)==0);
    CHECK(pickAt(21,71,p,0,false,42)==42);
    CHECK(pickAt(72,71,p,0,false,id)==id);
    CHECK(!pickAt(21,21,p,0,true,id));
    CHECK(pickAt(21,21,p,-.75f,true,id)==id);
    glFrontFace(GL_CW);
    CHECK(!pickAt(21,21,p,0,false,id));
    glFrontFace(GL_CCW);
    CHECK(dither.bind());
    glUniform1f(dither.uniform("uDitherAmount"),1);
    CHECK(!pickAt(21,22,dither,0,false,id));
    CHECK(pickAt(21,21,dither,0,false,id)==id);
    CHECK(record::draws.size()==1 && record::uploads==1);
    // A texture may be bound to the image shader before it becomes a sprite.
    shader("2D image shader");
    const auto tex=image();
    submit();
    CHECK(!pickAt(72,21,p,0,false,42));
    CHECK(render::findTexture(tex)->rgba.empty() && render::findTexture(tex)->alpha.size()==2);
    const auto device=last().state.texture;
    glTexSubImage2D(GL_TEXTURE_2D,0,1,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    checkError();
    CHECK(pickAt(72,21,p,0,false,42)==42);
    CHECK(!std::memcmp(record::image(device).at(1,0),pixels,4));
    CHECK(!std::memcmp(record::image(device).at(0,1),pixels+8,4));
    glTexSubImage2D(GL_TEXTURE_2D,0,0,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixels+4);
    CHECK(!pickAt(21,71,p,0,false,42));
    glTexSubImage2D(GL_TEXTURE_2D,0,2,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    checkError(GL_INVALID_VALUE);
    // No CPU copy when all texels have positive alpha. Exercise the ninth
    // column and the second row before upload and again after eviction.
    std::array<uint8_t,9*2*4> opaque;
    opaque.fill(1);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,9,2,0,GL_RGBA,GL_UNSIGNED_BYTE,opaque.data());
    glTexSubImage2D(GL_TEXTURE_2D,0,8,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixels+4);
    CHECK(!pickAt(95,75,p,0,false,id));
    glTexSubImage2D(GL_TEXTURE_2D,0,8,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    submit();
    CHECK(render::findTexture(tex)->alpha.empty() && render::findTexture(tex)->rgba.empty());
    CHECK(pickAt(95,75,p,0,false,id)==id);
    glTexSubImage2D(GL_TEXTURE_2D,0,8,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixels+4);
    CHECK(render::findTexture(tex)->alpha.size()==4);
    CHECK(!pickAt(95,75,p,0,false,id));
    CHECK(pickAt(80,75,p,0,false,id)==id && pickAt(95,25,p,0,false,id)==id);
    // Span the byte boundary on two rows with high-byte-zero UIDs.
    const uint8_t patch[]={0,0,0,0, 0,0,0,1, 0,0,0,1, 0,0,0,0};
    glTexSubImage2D(GL_TEXTURE_2D,0,7,0,2,2,GL_RGBA,GL_UNSIGNED_BYTE,patch);
    CHECK(!pickAt(80,25,p,0,false,163) && pickAt(95,25,p,0,false,163)==163);
    CHECK(pickAt(80,75,p,0,false,303)==303 && !pickAt(95,75,p,0,false,303));
    CHECK(pickAt(70,25,p,0,false,742)==742 && pickAt(70,75,p,0,false,1130)==1130);
    std::puts("PASS sprite alpha coverage, occluder depth, winding, dither, low and high UIDs");
}

void batching()
{
    auto p=shader("minimap shader");
    color(p,"uColor",white);
    std::vector<float> data(390*3);
    for (unsigned i=0; i<390; ++i) data[3*i]=float(i);
    mesh(data,{});
    glDrawArrays(GL_TRIANGLES,3,387);
    checkError();
    CHECK(record::draws.size()==2 && record::draws.front().vertices.size()==384);
    CHECK(record::draws.front().vertices[0].x==3 && last().vertices.size()==3);
    CHECK(last().vertices[0].x==387 && last().vertices[2].x==389);
    std::puts("PASS nonzero first and 384-vertex batch boundary");
}

void linesAndArcs()
{
    mesh({0,0,0,0,0,0},{});
    auto line=shader("line shader");
    Mat left=identity, right=identity;
    left[12]=-.5f; right[12]=.5f;
    matrix(line,"uMatrix0",left);
    matrix(line,"uMatrix1",right);
    color(line,"uColor",{.25f,.5f,.75f,.625f});
    glDrawArrays(GL_LINES,0,2);
    CHECK(last().vertices.size()==6 && !last().state.cullBack && last().vertices[0].a==.625f);
    CHECK(close(last().vertices[0].x,-.5f) && close(last().vertices[2].x,.5f));
    CHECK(close(last().vertices[1].y-last().vertices[0].y,2.f/720));
    glEnable(GL_LINE_SMOOTH);
    glDrawArrays(GL_LINES,0,2);
    CHECK(last().vertices.size()==18 && last().state.blend && last().vertices.back().a==0);
    auto gear=shader("gear shader");
    color(gear,"uInnerColor",{1,0,0,1});
    color(gear,"uOuterColor",{0,1,0,.5f});
    glUniform1f(gear.uniform("uAngle1"),0);
    glUniform1f(gear.uniform("uAngle2"),4);
    glUniform1f(gear.uniform("uRadius1"),1);
    glUniform1f(gear.uniform("uRadius2"),2);
    glDrawArrays(GL_POINTS,0,1);
    const auto &v=last().vertices;
    CHECK(v.size()==6 && v[0].r==1 && v[1].g==1 && v[1].a==.5f);
    CHECK(v[1].y<0 && close(v[1].x,2*std::cos(4.f*3.14159265f/180)));
    CHECK(close(v[5].x,1) && close(v[5].y,0));
    std::puts("PASS line matrices, pixel width, smoothing and arc interpolation");
}
#ifdef BARONY_TEST_WORLD_CHUNKS
#include "world.inc"
#endif
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "spinner.inc"
#endif
} // namespace

int main()
{
    lightClock();
    mainPass();
    guiTargets();
    for (auto test : {programs,framebuffer,ui,world,voxels,sprites,batching,linesAndArcs}) {
        record::reset();
        glViewport(0,0,1280,720);
        test();
        checkError();
        render::destroy();
        CHECK(record::images.empty() && record::bound==0);
    }
#ifdef BARONY_PS3_DEBUG_PROFILE
    record::reset();
    glViewport(0,0,1280,720);
    loadingSpinner();
    checkError();
    render::destroy();
    CHECK(record::images.empty() && record::bound==0);
#endif
#ifdef BARONY_TEST_WORLD_CHUNKS
    record::reset();
    glViewport(0,0,1280,720);
    worldCorners();
    checkError();
    render::destroy();
    CHECK(record::images.empty() && record::bound==0);
#endif
    std::printf("Completed recording GPU checks, desktop differences=%u\n",differences);
}
