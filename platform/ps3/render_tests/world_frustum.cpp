#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)
#include "world_mock.hpp"

using Matrix=std::array<float,16>;
using Point=std::array<float,4>;
Point transform(const Matrix& a,const Point& b) {
    Point out{};
    for(unsigned i=0;i<4;++i) out[i]=a[i]*b[0]+a[4+i]*b[1]+a[8+i]*b[2]+a[12+i]*b[3];
    return out;
}
Matrix product(const Matrix& a,const Matrix& b) {
    Matrix out{};
    for(unsigned i=0;i<16;i+=4) {
        const auto column=transform(a,{b[i],b[i+1],b[i+2],b[i+3]});
        std::copy(column.begin(),column.end(),out.begin()+i);
    }
    return out;
}

int main() {
    using namespace barony;
    using namespace render::world;
    for(unsigned i=0;i<64;++i) {
        const float center=32.f*i+16.f;
        CHECK(cell(center)==i);
        CHECK(cell(-center)==64 && cell(center+16)==64 && cell(center-16)==64);
        CHECK(cell(std::nextafter(center,0.f))==64 && cell(std::nextafter(center,2048.f))==64);
    }
    CHECK(cell(INFINITY)==64 && cell(NAN)==64 && cell(2064)==64);
    std::mt19937 r{328712};
    unsigned tally[3]{};
    Batch b{};
    for(unsigned trial=0;trial<512;++trial) {
        const float yaw=(r()%65536)/8192.f,pitch=(int(r()%65536)-32768)/(trial%2 ? 19000.f : 260000.f);
        const float c=std::cos(yaw),s=std::sin(yaw),u=std::cos(pitch),v=std::sin(pitch);
        Matrix view={c,v*s,-u*s,0, 0,u,v,0, s,-v*c,u*c,0, 0,0,0,1};
        const float x=(r()%40960)/20.f,y=(int(r()%8000)-4000)/20.f,z=(r()%40960)/20.f;
        const auto t=transform(view,{-x,-y,-z,1});
        std::copy(t.begin(),t.end(),view.begin()+12);
        const float scale=trial%3 ? -1.001f : -1.f-(r()%100)/1000.f;
        Matrix proj={(r()%3500)/1000.f+.5f,0,0,0, 0,(r()%3500)/1000.f+.5f,0,0,
                     0,0,scale,-1, 0,0,-4.002f,0};
        Matrix models[128]{};
        for(auto& m:models) {
            m={0,0,-1,0, 0,1,0,0, 1,0,0,0, 16.f+32*(r()%64),0,16.f+32*(r()%64),1};
            CHECK(!b.classify(m.data(),view.data(),proj.data(),false)); // cold or changed view
        }
        b.quads=100;
        b.begin(view.data(),proj.data(),0);
        CHECK(b.pending);
        const bool requested=b.requested;
        spu::stalled=trial%29==0;
        b.end();
        CHECK(b.retained==(requested && !spu::stalled));
        spu::stalled=false;
        std::memset(&spu::worldOut.table,255,sizeof(WorldFrustum)); // another job owns the DMA buffer
        auto stale=proj;
        stale[5]=std::nextafter(stale[5],0.f);
        for(auto& m:models) for(unsigned pillar=0;pillar<2;++pillar) {
            m[13]=pillar ? -16.f : 47.f;
            CHECK(!b.classify(m.data(),view.data(),stale.data(),pillar));
            const auto code=b.classify(m.data(),view.data(),proj.data(),pillar);
            CHECK(code<=2);
            ++tally[code];
            if(!code) continue;
            const auto mvp=product(proj,product(view,m));
            unsigned planes=15;
            const float height=pillar ? 65.f : 33.f;
            for(unsigned j=0;j<8;++j) {
                Point p={j&1 ? 17.f : -17.f,j&2 ? height : -height,j&4 ? 17.f : -17.f,1};
                for(auto clip:{transform(mvp,p),transform(proj,transform(view,transform(m,p)))}) {
                    if(code==WORLD_IN) {
                        for(unsigned k=0;k<3;++k) CHECK(std::fabs(clip[k])<clip[3]);
                    } else {
                        const float edge=clip[3]+.1f;
                        planes&=(clip[0]>edge)|((clip[0]<-edge)<<1)|((clip[1]>edge)<<2)|((clip[1]<-edge)<<3);
                    }
                }
            }
            CHECK(planes);
        }
    }
    CHECK(tally[0]>5000 && tally[1]>50000 && tally[2]>5000);
    std::printf("PASS scenery clip CPU/RSX fallback=%u outside=%u inside=%u\n",tally[0],tally[1],tally[2]);
}
