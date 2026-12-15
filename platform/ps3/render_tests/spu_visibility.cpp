// g++ -std=c++17 -O2 -ffp-contract=off -frounding-math platform/ps3/render_tests/spu_visibility.cpp
#include "../spu/kernel.h"
#include "../spu/opacity.h"
#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {
using Bytes = std::vector<unsigned char>;

// Traverse independently of the worker. Use the PPU's normalized dot product,
// walk every ray from target to source, then add the one-tile border.
Bytes reference(const ViewInput& in,const ViewParams& p) {
    const int w=p.w,h=p.h,n=w*h;
    Bytes seen(n),mask(n);
    auto visible=[&](int x,int y) {
        if(x==p.x && y==p.y) return true;
        const float dx=in.dx[x],dy=in.dy[y],len=dx*dx+dy*dy;
        if(len>=4.f) {
            const float scale=1.f/std::sqrt(len);
            if(p.forwardX*(dx*scale)+p.forwardY*(dy*scale)<p.cutoff) return false;
        }
        for(int u=std::max(0,p.x-1);u<=std::min(w-1,p.x+1);++u)
        for(int v=std::max(0,p.y-1);v<=std::min(h-1,p.y+1);++v) {
            if(in.blocked[u*h+v]) continue;
            const int ax=std::abs(x-u),ay=std::abs(y-v),steps=std::max(ax,ay);
            const int sx=(u>x)-(u<x),sy=(v>y)-(v<y);
            bool hit=false;
            for(int i=1;i<steps;++i) {
                const int a=x+sx*((i*ax+steps/2)/steps);
                const int b=y+sy*((i*ay+steps/2)/steps);
                if(in.blocked[a*h+b]) { hit=true; break; }
            }
            if(!hit) return true;
        }
        return false;
    };
    std::vector<int> queue{p.x*h+p.y};
    seen[queue.front()]=1;
    for(size_t i=0;i<queue.size();++i) {
        const int x=queue[i]/h,y=queue[i]%h;
        if(!visible(x,y)) continue;
        for(int a=std::max(0,x-1);a<=std::min(w-1,x+1);++a)
        for(int b=std::max(0,y-1);b<=std::min(h-1,y+1);++b) {
            const int j=a*h+b;
            mask[j]=1;
            if((a==x || b==y) && !seen[j] && !in.blocked[j]) {
                queue.push_back(j);
                seen[j]=1;
            }
        }
    }
    return mask;
}

unsigned tested=0,fallback=0;
void check(ViewInput& in,int w,int h,double x,double y,float angle,float cutoff) {
    ViewParams p{};
    p.w=w; p.h=h; p.x=std::clamp(int(x),0,w-1); p.y=std::clamp(int(y),0,h-1);
    p.forwardX=std::cos(angle); p.forwardY=std::sin(angle); p.cutoff=cutoff;
    for(int i=0;i<w;++i) in.dx[i]=float(i+.5-x);
    for(int i=0;i<h;++i) in.dy[i]=float(i+.5-y);
    const auto expected=reference(in,p);
    for(int mode : {FE_TONEAREST,FE_TOWARDZERO}) {
        alignas(128) ViewOutput out;
        std::fill_n(out.visible,w*h,0xff);
        out.ambiguous=0;
        if(std::fesetround(mode)) std::abort();
        barony_kernel(&in,&out,1,0,&p);
        if(std::fesetround(FE_TONEAREST)) std::abort();
        ++tested;
        bool usable=out.ambiguous<=VIEW_TIES;
        for(unsigned j=0;usable && j<out.ambiguous;++j) {
            const unsigned tie=out.ties[j];
            const float dx=in.dx[tie>>16],dy=in.dy[(tie>>8)&255],len=dx*dx+dy*dy;
            const float scale=len>=4 ? 1.f/std::sqrt(len) : 0.f;
            const bool behind=len>=4 && p.forwardX*(dx*scale)+p.forwardY*(dy*scale)<p.cutoff;
            usable=behind!=bool(tie&1);
        }
        if(!usable) { ++fallback; continue; }
        for(int i=0;i<w*h;++i) if(out.visible[i]!=expected[i]) {
            std::fprintf(stderr,"case %u %dx%d at %.9g,%.9g yaw %.9g cutoff %.9g tile %d,%d got %u expected %u\n",
                tested,w,h,x,y,angle,cutoff,i/h,i%h,unsigned(out.visible[i]),unsigned(expected[i]));
            std::abort();
        }
    }
}
}

int main() {
    alignas(128) ViewInput in{};
    std::mt19937 rng(0xbaa019u);
    std::uniform_real_distribution<double> unit(0,1);
    alignas(16) int32_t tiles[48];
    for(unsigned bits=0;bits<65536;++bits) {
        for(int i=0;i<16;++i) {
            tiles[3*i]=tiles[3*i+1]=tiles[3*i+2]=97;
            if(bits & (1u<<i)) tiles[3*i+(bits+i)%3]=(i&1) ? 246 : 0;
        }
        barony_opacity(tiles,in.blocked,16,246);
        for(int i=0;i<16;++i) if(in.blocked[i]!=!(bits & (1u<<i))) return 1;
    }
    std::fill_n(in.blocked,16,0);
    alignas(16) unsigned char masks[VIEW_TILE_LIMIT];
    for (unsigned h : {1u, 3u, 16u, 17u, 48u, 64u, 127u, 192u}) {
        for (unsigned n : {h, h*3, h*11, unsigned(VIEW_TILE_LIMIT)}) {
            for (unsigned i=0;i<n;++i) in.blocked[i]=rng()&1u;
            barony_neighbors(in.blocked,masks,n,h);
            const auto b=[&](unsigned i){ return unsigned(i>=n || in.blocked[i]); };
            for (unsigned i=0;i<n;++i) {
                const unsigned want=b(i)|(b(i+1)<<1)|(b(i+h)<<2)|(b(i-1)<<3)|(b(i-h)<<4);
                if (masks[i]!=want) return 1;
            }
        }
    }
    std::fill_n(in.blocked,VIEW_CELLS,0);
    rng.seed(0xbaa019u);
    // Regression for the fixed replay cameras. A cardinal offset of two
    // tiles is exactly representable and should not force a PPU fallback.
    check(in,64,64,43.5,13.5,2.35619449f,-.242f);
    if(fallback) return 1;
    check(in,1,1,0,0,0,0);
    check(in,192,1,-.25,0,0,.5f);
    check(in,1,192,0,193,-1.57f,-.5f);
    check(in,120,120,60.2,59.9,1.55f,-1);
    check(in,192,75,0,0,.2f,-.4f);
    check(in,75,192,74.99,191.99,-2.f,.4f);
    for(float d:{-.000001f,0.f,.000001f}) {
        check(in,21,21,10.5+d,10.5,0,0); // two-tile and cone ties
        check(in,21,21,10.2,10.2,0,std::sqrt(.5f)+d);
    }
    // Exercise consecutive jobs on one SPU. Keep the camera in one tile,
    // turn through the cone, then open and close a gap in an opaque wall.
    const unsigned priorFallback=fallback;
    for(int y=0;y<24;++y) in.blocked[18*24+y]=1;
    for(int i=0;i<24;++i)
        check(in,32,24,4.1+i*.03,12.8-i*.02,i*.27f,.173648f);
    for(int i=0;i<6;++i) {
        in.blocked[18*24+12]^=1;
        check(in,32,24,4.5,12.5,0,.173648f);
    }
    // Same bytes, different source tile. Then preserve the linear origin
    // and cell count while changing the map stride (5*24+12 == 4*32+4).
    check(in,32,24,5.5,12.5,0,.173648f);
    check(in,24,32,4.5,4.5,0,.173648f);
    if(fallback!=priorFallback) return 1;
    for(int i=0;i<3000;++i) {
        const int w=1+rng()%100,h=1+rng()%100;
        const double x=unit(rng)*w,y=unit(rng)*h;
        const unsigned density=(i%10==0)?100:rng()%45;
        for(int j=0;j<w*h;++j) in.blocked[j]=rng()%100<density;
        check(in,w,h,x,y,float(unit(rng)*6.283),float(unit(rng)*2-1));
    }
    if(fallback>tested/10) return 1;
    std::printf("PASS SPU visibility %u exact masks, %u CPU fallbacks\n",tested-fallback,fallback);
}
