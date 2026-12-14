// g++ -std=c++17 -O2 -Wall -Wextra -Werror platform/ps3/render_tests/roof_cover.cpp
#include "../roof_cover.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
using namespace barony::render::roof;
using barony::gpu::State;
using Point=std::array<float,3>;
using Quad=std::array<Point,6>;
static_assert(sizeof(Quad)==6*3*sizeof(float));
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)

// Chunk::build emits two triangles ABC, ACD. Keep the original corner
// order to check which cell owns each face, including opposing normals.
Quad square(Point a,Point b,Point c,Point d) { return {a,b,c,a,c,d}; }
const Quad east=square({128,16,96},{128,-16,96},{128,-16,64},{128,16,64});
const Quad south=square({96,16,96},{96,-16,96},{128,-16,96},{128,16,96});
const Quad west=square({96,16,64},{96,-16,64},{96,-16,96},{96,16,96});
const Quad north=square({128,16,64},{128,-16,64},{96,-16,64},{96,16,64});
const Quad under=square({96,16,64},{128,16,64},{128,16,96},{96,16,96});
Quad move(Quad q,float dx,float dy,float dz) {
    for(auto& p:q) { p[0]+=dx; p[1]+=dy; p[2]+=dz; }
    return q;
}
const unsigned char* bytes(const Quad& q) {
    return reinterpret_cast<const unsigned char*>(q.data());
}
State opaque() {
    State s{};
    s.viewport={0,0,1280,720};
    s.cullBack=s.depthTest=true;
    return s;
}

void normals() {
    Faces f{};
    const auto check=[&](const Quad& q,unsigned x,unsigned z,unsigned side) {
        f.parse(bytes(q),6,1);
        CHECK(f.count==1 && f.entries[0].x==x && f.entries[0].z==z && f.entries[0].mask==side);
    };
    for(unsigned level=0;level<2;++level) {
        check(move(east,0,32*level,0),3,2,Grid::East<<(8*level));
        check(move(south,0,32*level,0),3,2,Grid::South<<(8*level));
        check(move(west,0,32*level,0),3,2,Grid::West<<(8*level));
        check(move(north,0,32*level,0),3,2,Grid::North<<(8*level));
    }
    check(under,3,2,Grid::Under);
    check(square(west[0],west[5],west[2],west[1]),2,2,Grid::East);
    check(move(east,60*32,0,61*32),63,63,Grid::East);
    check(move(west,-96,0,-64),0,0,Grid::West);
    std::array<Quad,3> group{east,south,under};
    f.parse(reinterpret_cast<const unsigned char*>(group.data()),18,2);
    CHECK(f.count==1 && f.entries[0].mask==(Grid::East|Grid::South|Grid::Under));
}

void malformed() {
    Faces f{};
    const auto reject=[&](const Quad& q,unsigned n=6) {
        f.parse(bytes(q),n,3);
        CHECK(!f.count);
    };
    for(unsigned n=0;n<6;++n) reject(west,n);
    reject(move(west,.5f,0,0));                    // fractional tile
    reject(move(west,0,64,0));                     // above both storeys
    reject(move(east,-128,0,0));                   // negative owner X
    reject(move(north,0,0,62*32));                // Z >= 64
    reject(move(under,0,32,0));                    // wrong ceiling height
    reject(square(under[0],under[5],under[2],under[1])); // upward floor
    reject(square(west[0],west[0],west[2],west[5]));
    reject(square(west[0],west[1],west[2],west[1]));
    // These endpoint deltas round to exactly -32.f even though the
    // vertices do not quite meet the adjacent tile.
    auto edge=move(east,0,0,-64);
    edge[5][2]=1e-7f;
    reject(edge);
    reject(square(edge[0],edge[5],edge[2],edge[1]));
    for(unsigned i=0;i<6;++i) {
        auto q=west;
        q[i][2]+=.25f;
        reject(q);
        q[i][2]=std::numeric_limits<float>::quiet_NaN();
        reject(q);
        q[i][2]=std::numeric_limits<float>::infinity();
        reject(q);
    }
    // More unique cells than the per-chunk budget must drop coverage.
    std::array<Quad,65> overflow;
    for(unsigned i=0;i<65;++i) overflow[i]=move(under,int(i%64)*32-96,0,int(i/64)*32-64);
    f.parse(reinterpret_cast<const unsigned char*>(overflow.data()),65*6,4);
    CHECK(f.count==64 && f.entries[63].x==63 && f.entries[63].z==0);
}

void states() {
    Layer l{};
    auto s=opaque();
    l.record(s,bytes(west),6,1,5);
    l.finish();
    CHECK(!l.ready && !l.grid.cells[3][2]);
    for(unsigned i=0;i<11;++i) {
        auto bad=s;
        switch(i) {
            case 0: bad.frontCW=true; break;
            case 1: bad.blend=true; break; // also set for dithered world draws
            case 2: bad.alphaTest=true; break;
            case 3: bad.depthTest=false; break;
            case 4: bad.depthWrite=false; break;
            case 5: bad.nearDepth=.01f; break;
            case 6: bad.farDepth=.99f; break;
            case 7: bad.viewport.w=1279; break;
            case 8: bad.viewport.h=719; break;
            case 9: bad.scissorEnabled=true; bad.scissor={0,0,1279,720}; break;
            case 10: break; // missing position-stream version
        }
        l.begin(8,8,1.5f,0,2.5f);
        l.record(bad,bytes(west),6,i==10 ? 0 : 1,5);
        l.finish();
        CHECK(!l.ready && !l.generation && !l.grid.cells[3][2]);
    }
    s.scissorEnabled=true;
    s.scissor=s.viewport;
    l.begin(8,8,1.5f,0,2.5f);
    l.record(s,bytes(west),6,1,5);
    ++s.viewport.x;
    s.scissor=s.viewport;
    l.record(s,bytes(north),6,2,6);
    l.finish();
    CHECK(l.ready && l.grid.cells[3][2]==Grid::West);
    l.reset();
    CHECK(!l.ready && !l.recording);
    l.begin(65,8,1,0,1); CHECK(!l.recording);
    l.begin(8,0,1,0,1); CHECK(!l.recording);
    l.begin(8,8,8,0,1); CHECK(!l.recording);
    l.begin(8,8,1,4.5f,1); CHECK(l.recording);
    l.begin(8,8,1,9,1); CHECK(!l.recording);
    l.begin(8,8,1,0,std::numeric_limits<float>::quiet_NaN()); CHECK(!l.recording);
}

void solve() {
    Layer l{};
    const auto s=opaque();
    std::array<Quad,2> wall{west,move(west,0,32,0)};
    const auto frame=[&](float x,float y,uint64_t version,unsigned n=12,unsigned vao=2) {
        l.begin(8,8,x,y,2.5f);
        CHECK(l.recording && !l.ready);
        l.record(s,reinterpret_cast<const unsigned char*>(wall.data()),n,version,vao);
        l.finish();
        CHECK(!l.recording && l.ready);
    };
    frame(1.5f,0,1);
    CHECK(l.generation==1 && l.grid.cells[3][2]==Grid::West*0x101);
    CHECK(!l.solution.blocked(2,2) && l.solution.blocked(3,2) && l.solution.blocked(7,2));
    CHECK(!l.solution.blocked(3,3) && !l.solution.blocked(8,2));
    frame(1.5f,0,1);
    CHECK(l.generation==1 && l.solution.blocked(3,2));
    frame(2.625f,0,1); // near plane can clip the wall at X=3
    CHECK(l.generation==2 && !l.solution.blocked(3,2));
    frame(2.5f,0,1);
    CHECK(l.generation==3 && l.solution.blocked(3,2));
    frame(2.5f,1,1);
    CHECK(l.generation==4 && l.solution.blocked(3,2));
    frame(2.5f,1,1,6); // same version, shorter draw
    CHECK(l.generation==5 && !l.solution.blocked(3,2));
    frame(2.5f,1,1);
    CHECK(l.generation==6 && l.solution.blocked(3,2));
    wall[1]=move(north,0,32,0);
    frame(2.5f,1,2); // same VAO and length, replacement stream
    CHECK(l.generation==7 && !l.solution.blocked(3,2));
    wall[1]=move(west,0,32,0);
    frame(2.5f,1,3,12,258); // alias the first VAO cache slot
    CHECK(l.generation==8 && l.solution.blocked(3,2));
    frame(2.5f,1,4);
    CHECK(l.generation==8 && l.solution.blocked(3,2)); // same coverage
    l.begin(8,8,2.5f,1,2.5f);
    l.finish();
    CHECK(!l.ready && !l.recording);
}
// Compare scanline exclusion to all eight corners of the world column.
void frustum() {
    Frustum f{};
    unsigned excluded=0,visible=0;
    for(unsigned i=0;i<40;++i) {
        float m[16];
        for(unsigned j=0;j<16;++j) m[j]=1.9f*std::sin((i+j*17)*.31f);
        m[12]*=128; m[13]*=128; m[15]*=512;
        const unsigned w=31+i%16,h=23+i%20;
        f.compute(m,w,h);
        f.compute(m,w,h);
        for(unsigned x=0;x<w;++x) for(unsigned z=0;z<h;++z) {
            double edge=1e20;
            for(unsigned row=0;row<2;++row) for(double s:{-1.,1.}) {
                double maximum=-1e20;
                for(unsigned j=0;j<8;++j) {
                    double p[]={32.*(x+(j&1)),(j&2)?48.:-16.,32.*(z+((j>>2)&1)),1.};
                    double v=0;
                    for(unsigned k=0;k<4;++k) v+=(m[k*4+3]+s*m[k*4+row])*p[k];
                    maximum=std::max(maximum,v);
                }
                edge=std::min(edge,maximum);
            }
            if(f.mask.cells[x][z]) { CHECK(edge < -3.99); ++excluded; }
            else { CHECK(edge > -4.01); ++visible; }
        }
    }
    CHECK(excluded>5000 && visible>5000);
}
} // namespace

int main() {
    normals();
    malformed();
    states();
    solve();
    frustum();
    std::puts("PASS roof faces, malformed geometry, draw states, stream revisions and camera reuse");
}
