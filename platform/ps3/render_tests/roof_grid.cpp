// g++ -std=c++17 -O2 -Wall -Wextra -Werror platform/ps3/render_tests/roof_grid.cpp
#include "../roof_grid.hpp"
#include "../spu/roof.h"
#include <cstring>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>

namespace {
using barony::render::roof::Grid;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)

void entrances() {
    Grid g;
    g.cells[2][2]=Grid::Above;
    g.cells[1][2]=Grid::East | (Grid::East<<8);
    g.cells[3][2]=Grid::West | Grid::Under;
    g.cells[2][1]=(Grid::South<<8) | Grid::Under;
    g.cells[2][3]=Grid::North<<8;
    g.cells[3][3]=Grid::Under | (Grid::West<<8);
    g.solve(5,5,2.5f,2.5f);
    CHECK(!g.blocked(2,2));
    CHECK(g.blocked(1,2) && g.blocked(0,2)); // wall blocks both storeys
    CHECK(!g.blocked(3,2) && !g.blocked(4,2));
    CHECK(g.blocked(2,1) && !g.blocked(2,0)); // light enters from below
    CHECK(!g.blocked(2,3) && !g.blocked(3,3));
    g.cells[3][3]|=Grid::North<<8;
    g.solve(5,5,2.5f,2.5f);
    CHECK(g.blocked(3,3)); // both horizontal entrances and underside
    g.cells[1][2]=0;
    g.cells[2][2]|=Grid::Under;
    g.solve(5,5,2.5f,2.5f);
    CHECK(g.blocked(2,2) && !g.blocked(1,2) && !g.blocked(0,2));
    CHECK(!g.blocked(5,0) && !g.blocked(0,5) && !g.blocked(~0u,~0u));
    g.solve(65,5,2.5f,2.5f);
    CHECK(!g.blocked(2,2));
    g.solve(5,5,std::numeric_limits<float>::quiet_NaN(),2.5f);
    CHECK(!g.blocked(2,2));
    g.solve(5,5,2.5f,5.f);
    CHECK(!g.blocked(2,2));
}

void boundaries() {
    Grid g;
    g.cells[1][2]=Grid::East*0x101;
    g.cells[3][2]=Grid::West*0x101;
    g.cells[2][1]=Grid::South*0x101;
    g.cells[2][3]=Grid::North*0x101;
    for(float offset : {0.f,.125f,.375f,.376f,.5f,.624f,.625f,.875f}) {
        g.solve(5,5,2+offset,2+offset);
        CHECK(g.blocked(1,2)==(offset>.375f));
        CHECK(g.blocked(3,2)==(offset<.625f));
        CHECK(g.blocked(2,1)==(offset>.375f));
        CHECK(g.blocked(2,3)==(offset<.625f));
    }
    g={};
    g.cells[0][0]=Grid::Under;
    g.solve(1,1,0,0);
    CHECK(g.blocked(0,0));
    g.cells[63][63]=Grid::Under | ((Grid::West|Grid::North)<<8);
    g.solve(64,64,0,0);
    CHECK(g.blocked(63,63));
    g.solve(64,64,63.5f,63.5f);
    CHECK(g.blocked(63,63) && !g.blocked(0,0));
}

// Independent geometric check. Scale the two storeys to [0,1] and [1,2].
// Intersect an eye-to-target ray with the ceiling and each crossed wall
// plane, reading only the original submitted face bits.
struct Point { double x,z,y; };
bool hit(const Grid& g,Point eye,Point target) {
    const Point d{target.x-eye.x,target.z-eye.z,target.y-eye.y};
    const double under=(1-eye.y)/d.y;
    if(g.cells[unsigned(eye.x+under*d.x)][unsigned(eye.z+under*d.z)] & Grid::Under) return true;
    for(int axis=0;axis<2;++axis) {
        const double start=axis ? eye.z : eye.x, delta=axis ? d.z : d.x;
        if(delta==0) continue;
        const unsigned face=axis ? (delta>0 ? Grid::North : Grid::South)
                                 : (delta>0 ? Grid::West : Grid::East);
        for(unsigned edge=1;edge<(axis ? g.height : g.width);++edge) {
            const double t=(edge-start)/delta;
            if(!(t>0 && t<1) || std::abs(edge-start)<=.375) continue;
            const unsigned cell=edge-(delta<0);
            const unsigned x=axis ? unsigned(eye.x+t*d.x) : cell;
            const unsigned z=axis ? cell : unsigned(eye.z+t*d.z);
            if(g.cells[x][z] & (face<<(eye.y+t*d.y>1 ? 8 : 0))) return true;
        }
    }
    return false;
}

void randomized() {
    std::mt19937 rng(0x505333);
    std::uniform_real_distribution<double> unit(.00001,.99999);
    unsigned checks=0;
    for(unsigned n=0;n<2500;++n) {
        Grid g;
        const unsigned w=1+rng()%12,h=1+rng()%12;
        for(unsigned x=0;x<w;++x) for(unsigned z=0;z<h;++z)
            g.cells[x][z]=rng() & 0x0f2f;
        const float ex=rng()%w+(n%3 ? float(unit(rng)) : 0.f);
        const float ez=rng()%h+(n%5 ? float(unit(rng)) : 0.f);
        RoofCells in,out;
        std::memcpy(in.row,g.cells,sizeof in.row);
        const auto job=roof_job(w,h,ex,ez);
        roof_solve(&job,&in,&out);
        g.solve(w,h,ex,ez);
        for(unsigned x=0;x<w;++x)
            CHECK(!std::memcmp(g.cells[x],out.row[x],h*sizeof(uint16_t)));
        for(unsigned x=0;x<w;++x) for(unsigned z=0;z<h;++z) if(g.blocked(x,z)) {
            for(unsigned i=0;i<6;++i) {
                CHECK(hit(g,{ex,ez,unit(rng)},{x+unit(rng),z+unit(rng),1+unit(rng)}));
                ++checks;
            }
        }
    }
    CHECK(checks>100000);
    std::printf("PASS roof grid: 2500 maps, %u blocked rays\n",checks);
}
}
int main() { entrances(); boundaries(); randomized(); }
