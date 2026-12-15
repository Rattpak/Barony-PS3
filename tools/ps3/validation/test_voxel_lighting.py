"""Compare each voxel program's uniforms with the original per-draw writes."""
from pathlib import Path
import subprocess
import tempfile

FIXTURE = r"""
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "platform/ps3/uniforms.hpp"
#include "math.inc"
using real_t=double;
using Vector4=vec4_t;
using Uint32=unsigned;
using Uint8=unsigned char;
using GLfloat=float;
using GLint=int;
constexpr int MAXPLAYERS=4, REALCOLORS=1, USERFLAG2=0, TOOL_BLINDFOLD_TELEPATHY=2, TICKS_PER_SECOND=50;
constexpr double PI=3.14159265358979323846;
unsigned ticks;
bool intro;
double getLightAtModifier=1;
struct view_t { double x,y,z; } cameras[MAXPLAYERS];
void actMonster() {}
void actGoldBag() {}
void actColliderDecoration() {}
struct Entity {
    bool flags[1]{}, highlighted=false;
    void (*behavior)()=nullptr;
    double grayscaleGLRender=0,mistformGLRender=0,highlightForUIGlow=0;
    int monsterEntityRenderAsTelepath=0,goldTelepathy=0,colliderTelepathy=0;
    vec4_t lightBonus{0.f};
    unsigned ticks=0,parent=0;
    unsigned getUID() const { return 0x81234567; }
    bool bEntityHighlightedForPlayer(int) const { return highlighted; }
    bool isInertMimic() const { return false; }
} parent;
Entity* uidToEntity(unsigned uid) { return uid ? &parent : nullptr; }
bool monsterChangesColorWhenAlly(void*,Entity*) { return true; }
struct Player { Entity* entity; } player{&parent}, *players[MAXPLAYERS]{&player};
struct Mask { int type; } mask{TOOL_BLINDFOLD_TELEPATHY};
struct Stats { Mask* mask; } equipped{&mask}, *stats[MAXPLAYERS]{&equipped};
template<class T> struct ConsoleVariable {
    T value;
    ConsoleVariable(const char*, T initial):value(initial) {}
    T* operator->(){ return &value; }
    T& operator*(){ return value; }
};
struct Shader {
    int uniform(const char* s) const { return barony::render::uniforms::location(s); }
} voxelShader,voxelDitheredShader,other;
struct State { float data[barony::render::Count][16]{}; } *bound;
unsigned writes;
void glUniform4fv(int i,int,const float* value) { ++writes; std::memcpy(bound->data[i],value,16); }
void glUniformMatrix4fv(int i,int,bool,const float* value) { ++writes; std::memcpy(bound->data[i],value,64); }
#define GL_CHECK_ERR(e) e
#define BNY_RENDER_TIMER(e)
namespace barony::scene_check { bool reference; }
namespace stock {
#include "lighting.inc"
}
#define BARONY_PS3
#include "lighting.inc"

int main() {
    State original[3]{}, actual[3]{};
    Entity e;
    Shader* programs[]={&voxelShader,&voxelDitheredShader,&other};
    auto draw=[&](int i,int mode=REALCOLORS,bool remap=true) {
        bound=&original[i];
        auto copy=e;
        stock::uploadLightUniforms(cameras,*programs[i],&copy,mode,remap);
        bound=&actual[i];
        writes=0;
        uploadLightUniforms(cameras,*programs[i],&e,mode,remap);
        assert(!std::memcmp(original,actual,sizeof actual));
        assert(e.highlightForUIGlow==copy.highlightForUIGlow);
        return writes;
    };
    assert(draw(0)==5 && draw(0)==0 && draw(1)==5 && draw(0)==0 && draw(1)==0);
    e.lightBonus.x=-0.f;
    assert(draw(0)==1 && draw(0)==0 && draw(1)==1);
    cameras[0].x=1;
    assert(draw(0)==1);
    getLightAtModifier=.9;
    assert(draw(0)==1);
    assert(draw(0,0)==5 && draw(0)==5);
    barony::scene_check::reference=true;
    assert(draw(0)==5 && draw(0)==5);
    barony::scene_check::reference=false;
    assert(draw(0)==5);
    for(ticks=0;ticks<4096;++ticks) {
        e.ticks=ticks;
        e.grayscaleGLRender=ticks&1;
        e.flags[USERFLAG2]=ticks&2;
        e.mistformGLRender=(ticks>>2 & 3)*.7;
        e.monsterEntityRenderAsTelepath=ticks&16;
        e.highlighted=ticks&32;
        e.parent=ticks&64;
        parent.highlighted=ticks&128;
        parent.highlightForUIGlow=.37;
        draw(ticks%3,ticks%17!=0,ticks%11!=0);
    }
    std::puts("PASS voxel uniforms, repeated scenery, dither, telepathy, color effects and picking");
}
"""

if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    source = (root / "src/opengl.cpp").read_text()
    types = (root / "src/main.hpp").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "math.inc").write_text(types[types.index("typedef struct vec4 {"):types.index("} mat4x4_t;") + 11])
        Path(tmp, "lighting.inc").write_text(source[source.index("static vec4_t* HSVtoRGB"):source.index("const Vector4 defaultBrightness")])
        Path(tmp, "test.cpp").write_text(FIXTURE)
        for flags in (["-O2"], ["-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]):
            subprocess.run(["g++", "-I", str(root), "-std=c++17", *flags, "test.cpp", "-o", "test"],
                           cwd=tmp, check=True)
            subprocess.run(["./test"], cwd=tmp, check=True)
