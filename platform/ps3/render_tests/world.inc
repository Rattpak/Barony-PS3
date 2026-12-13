// Include the actual chunk generator with a synthetic map and recording VBOs.
constexpr int MAPLAYERS=3, OBSTACLELAYER=1, TRANSPARENT_TILE=999, numtiles=510, MAP_FLAG_CEILINGTILE=0;
struct map_t { int width=40,height=40,tiles[40*40*3]{},flags[1]{}; };
struct Chunk {
    int x=0,y=0,w=0,h=0,indices=0;
    GLuint vao=0;
    std::vector<int> tiles;
    void build(const map_t&,bool,int,int,int,int);
    void buildBuffers(const std::vector<float>& points,const std::vector<float>& uv,
                      const std::vector<float>& colors) {
        vao=mesh(points,uv);
        attr(2,3,colors);
    }
};
#define BARONY_PS3
#pragma GCC diagnostic push
// The upstream builder computes lavaTexture twice without reading it.
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "world_chunk.inc"
#pragma GCC diagnostic pop
#undef BARONY_PS3

void worldCorners() {
    namespace atlas=ps3::tiles;
    namespace cache=barony::render::corners;
    auto p=shader("worldShader");
    glUniform1i(p.uniform("uTextures"),2);
    glUniform1i(p.uniform("uLightmap"),1);
    const float dims[]{40,40};
    glUniform2fv(p.uniform("uMapDims"),1,dims);
    color(p,"uLightFactor",{.5f,1,.89f,1});
    texture(1);
    float light[40*40*4];
    for(int i=0;i<40*40*4;++i) light[i]=((i*31)%131)/100.f;
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,40,40,0,GL_RGBA,GL_FLOAT,light);
    image(2);
    glActiveTexture(GL_TEXTURE0);
    const int cells[]{1,2,3,4,5,6,7,8};
    CHECK(atlas::animations.add(1,cells,9));
    map_t map;
    for(int i=0;i<1600;++i) {
        const unsigned s=unsigned(i)*0x9e3779b9u^0x7c7c7c7c;
        map.tiles[i*3]=i%97==0?0:i%13==0?22:i%31==0?65:1;
        map.tiles[i*3+1]=((s>>21)%100)<24?27:0;
        map.tiles[i*3+2]=((s>>16)%100)>95?0:54;
    }
    std::array<Chunk,100> chunks;
    unsigned vertices=0;
    for(int i=0;i<100;++i) {
        auto& c=chunks[i];
        c.build(map,i%2,i/10*4,i%10*4,4,4);
        vertices+=c.indices;
    }
    CHECK(vertices>20000);
    auto compare=[](const auto& baseline,const auto& candidate) {
        CHECK(baseline.size()==candidate.size());
        for(size_t i=0;i<baseline.size();++i) {
            const auto& a=baseline[i];
            const auto& b=candidate[i];
            CHECK(a.scene==b.scene && a.target==b.target && a.state.texture==b.state.texture);
            CHECK(a.vertices.size()==b.vertices.size() && a.bias.size()==b.bias.size());
            CHECK(!std::memcmp(a.vertices.data(),b.vertices.data(),a.vertices.size()*sizeof(gpu::Vertex)));
            if(!a.bias.empty()) CHECK(!std::memcmp(a.bias.data(),b.bias.data(),a.bias.size()*sizeof(gpu::Bias)));
        }
    };
    // Synchronize all inputs and alternate which path runs first.
    for(int fog:{0,1}) {
        color(p,"uCameraPos",{16,0,0,1});
        color(p,"uFogColor",{.75f,0,1,.5f});
        color(p,"uColorAdd",{.01f,.23f,.15f,0});
        glUniform1f(p.uniform("uFogDistance"),fog?1400:0);
        cache::hits=0;
        std::vector<unsigned> times[2];
        const unsigned frames=std::getenv("BENCHMARK_CORNERS")?80:10;
        for(unsigned frame=0;frame<frames;++frame) {
            atlas::selectFrame(frame%8);
            Mat view=identity;
            view[0]=.82f; view[1]=-.13f; view[8]=.34f; view[9]=.22f; view[12]=float(frame)*-.41f;
            Mat proj=identity;
            proj[11]=-1; proj[15]=0; proj[8]=.312f; proj[5]=1.75f;
            matrix(p,"uView",view);
            matrix(p,"uProj",proj);
            std::vector<record::Draw> first;
            for(unsigned trial=0;trial<2;++trial) {
                cache::enabled=(frame+trial)%2;
                record::draws.clear();
                const auto start=std::chrono::steady_clock::now();
                for(auto& c:chunks) if(c.indices) {
                    glBindVertexArray(c.vao);
                    submit(c.indices);
                }
                const auto elapsed=std::chrono::steady_clock::now()-start;
                times[cache::enabled].push_back(unsigned(
                    std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()));
                if(!trial) first=record::draws;
                else compare(first,record::draws);
            }
        }
        CHECK(cache::hits>frames*vertices/2);
        std::fprintf(stderr,"PASS world fog=%d vertices=%u reused=%u\n",fog,frames*vertices,cache::hits);
        if(std::getenv("BENCHMARK_CORNERS")) {
            for(auto& t:times) std::sort(t.begin(),t.end());
            std::fprintf(stderr,"World median us baseline=%u trial=%u\n",
                         times[0][frames/2],times[1][frames/2]);
        }
    }
    // A duplicate position with a different color must miss even on the
    // same triangle. Sample an offscreen target to exercise the flipped V,
    // start at a nonzero index and cross the batch boundary.
    glActiveTexture(GL_TEXTURE0+2);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glActiveTexture(GL_TEXTURE0);
    std::vector<float> xyz(397*3,32),uv(397*2),rgb(397*3,1);
    for(unsigned i=0;i<397;++i) {
        rgb[3*i]=i%3==0 ? 0.f : 1.f;
        atlas::encode(i%16,i%2,(i/2)%2,uv[2*i],uv[2*i+1]);
    }
    mesh(xyz,uv);
    attr(2,3,rgb);
    record::draws.clear();
    cache::enabled=false;
    glDrawArrays(GL_TRIANGLES,4,392);
    auto reference=record::draws;
    CHECK(reference.size()==2 && reference.back().vertices.size()==6);
    record::draws.clear();
    cache::enabled=true;
    glDrawArrays(GL_TRIANGLES,4,392);
    compare(reference,record::draws);
    cache::enabled=false;
    atlas::animations.clear();
}
