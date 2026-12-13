#pragma once

#include <stdint.h>

// A split UID scene shared by the single-pixel and RSX test executables.
// Two 32:9 views sit in the middle of a square target. The second player
// sees different IDs and the reverse cutout pattern in the foreground.
namespace barony::picking::scene {
constexpr int Width=128, Height=36, Top=28;
constexpr uint32_t door[2]={303,285}, item[2]={163,173};
constexpr uint32_t npc[2]={0x89abcdefu,0x01020304u};
constexpr uint32_t sprite[2]={0xf15ac7e9u,0x8246abe1u};
constexpr uint8_t rows[2][2]={{9,6},{6,9}};
struct Plane {
    int left,top,right,bottom;
    float z;
    uint32_t uid;
    bool cutout=false;
};

// Submit a wall before the NPC and a door after the nearer item. These
// orderings require a working strict depth test, including UID alpha zero.
template<typename Emit>
bool draw(unsigned player,Emit emit) {
    return emit(Plane{96,4,112,32,0.f,0})
        && emit(Plane{32,8,64,24,-.25f,item[player]})
        && emit(Plane{16,4,80,32,.5f,door[player]})
        && emit(Plane{80,6,120,30,.25f,npc[player]})
        && emit(Plane{40,10,88,26,-.5f,sprite[player],true});
}

// Analytic reference in local pixel coordinates. No texture lookup, triangle
// interpolation, depth-buffer comparison or UID packing is shared with it.
constexpr uint32_t expected(unsigned player,int x,int y) {
    if (y<4 || y>=32 || x<16 || x>=120) return 0;
    if (x>=40 && x<88 && y>=10 && y<26) {
        const bool edge=x<52 || x>=76;
        if ((edge==(y<18)) != bool(player)) return sprite[player];
    }
    if (x>=32 && x<64 && y>=8 && y<24) return item[player];
    if (x<80) return door[player];
    if (y<6 || y>=30 || (x>=96 && x<112)) return 0;
    return npc[player];
}
} // namespace barony::picking::scene
