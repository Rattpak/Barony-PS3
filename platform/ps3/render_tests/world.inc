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
#pragma GCC diagnostic push
// The upstream builder computes lavaTexture twice without reading it.
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "world_chunk.inc"
#pragma GCC diagnostic pop

void worldCorners() {
    namespace atlas=ps3::tiles;
    namespace cache=barony::render::corners;
    CHECK(!cache::bytes);
    cache::builds=0;
    auto p=shader("worldShader");
    glUniform1i(p.uniform("uTextures"),2);
    glUniform1i(p.uniform("uLightmap"),1);
    const float dims[]{40,40};
    glUniform2fv(p.uniform("uMapDims"),1,dims);
    color(p,"uLightFactor",{.5f,1,.89f,1});
    const auto originalLight=texture(1);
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
    enum Mode { Additive, Fogged, Plain };
    for(auto mode:{Additive,Fogged,Plain}) {
        color(p,"uCameraPos",{16,0,0,1});
        color(p,"uFogColor",{.75f,0,1,.5f});
        if(mode==Plain) {
            atlas::animations.clear();
            color(p,"uColorAdd",{0,0,0,0});
            for(auto& c:chunks) {
                glDeleteVertexArrays(1,&c.vao);
                c=Chunk{};
            }
            cache::builds=0;
            for(int i=0;i<100;++i) chunks[i].build(map,i%2,i/10*4,i%10*4,4,4);
        } else color(p,"uColorAdd",{.01f,.23f,.15f,0});
        glUniform1f(p.uniform("uFogDistance"),mode==Fogged?1400:0);
        cache::hits=0;
        cache::direct=0;
        record::indexedQuads=0;
        std::vector<unsigned> times[3];
        unsigned reused[3]{};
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
            for(unsigned trial=0;trial<3;++trial) {
                const auto path=(frame+trial)%3;
                cache::enabled=path!=0;
                cache::indexed=path==2;
                const auto before=cache::hits;
                record::draws.clear();
                const auto start=std::chrono::steady_clock::now();
                for(auto& c:chunks) if(c.indices) {
                    glBindVertexArray(c.vao);
                    submit(c.indices);
                }
                const auto elapsed=std::chrono::steady_clock::now()-start;
                reused[path]+=cache::hits-before;
                times[path].push_back(unsigned(
                    std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()));
                if(!trial) first=record::draws;
                else compare(first,record::draws);
            }
        }
        CHECK(reused[1]>frames*vertices/2 && reused[2]>=reused[1]);
        CHECK((cache::direct>0)==(mode==Plain));
        CHECK((record::indexedQuads>0)==(mode==Plain));
        CHECK(cache::bytes==vertices*2 && cache::builds==chunks.size());
        std::fprintf(stderr,"PASS world fog=%d vertices=%u reused=%u indexed=%u bytes=%u direct=%u\n",
            mode==Fogged,frames*vertices,reused[1],reused[2],cache::bytes,cache::direct);
        if(std::getenv("BENCHMARK_CORNERS")) {
            for(auto& t:times) std::sort(t.begin(),t.end());
            std::fprintf(stderr,"World median us baseline=%u hash=%u indexed=%u\n",
                         times[0][frames/2],times[1][frames/2],times[2][frames/2]);
        }
    }
    // Reuse the whole packed vertex stream only when the camera, chunk
    // and every sampled light texel still match, including border texels.
    {
        auto& c=chunks[44];
        CHECK(c.indices>=48 && c.indices<=384);
        glBindVertexArray(c.vao);
        auto verify=[&](bool hit) {
            record::draws.clear();
            barony::scene_check::reference=true;
            submit(c.indices);
            const auto expected=record::draws;
            record::draws.clear();
            barony::scene_check::reference=false;
            cache::reusedChunks=0;
            submit(c.indices);
            compare(expected,record::draws);
            CHECK(cache::reusedChunks==unsigned(hit));
        };
        matrix(p,"uView",identity);
        verify(false); verify(false); verify(true);
        auto change=[&](unsigned x,unsigned y) {
            light[4*(y*40+x)]+=1;
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D,originalLight);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,40,40,0,GL_RGBA,GL_FLOAT,light);
            glActiveTexture(GL_TEXTURE0);
        };
        change(0,0); verify(true);
        change(16,17); verify(false); verify(true);
        change(20,20); verify(false); verify(true);
        color(p,"uLightFactor",{.5f,-0.f,.89f,1}); verify(false); verify(true);
        color(p,"uLightFactor",{.5f,1,.89f,1}); verify(false);
        auto shifted=identity;
        shifted[12]=.03125f;
        matrix(p,"uView",shifted);
        verify(false); verify(false); verify(true);
        std::fprintf(stderr,"PASS world quad reuse, movement and live lightmap borders\n");
    }
#ifdef BARONY_TEST_WORLD_MASK
    {
        // Compare every surviving triangle byte for byte with the full
        // stream. Prove rejected faces independently, using the original
        // clip vertices instead of the worker's packed descriptors.
        namespace worker=barony::spu;
        const auto invisible=[](const gpu::Vertex* q) {
            for(float sign:{-1.f,1.f}) {
                bool outsideX=true,outsideY=true;
                for(unsigned i=0;i<6;++i) {
                    outsideX&=q[i].w+sign*q[i].x<0;
                    outsideY&=q[i].w+sign*q[i].y<0;
                }
                if(outsideX || outsideY) return true;
            }
            for(unsigned i=0;i<6;++i) if(q[i].w<=2) return false;
            for(unsigned i:{0u,3u}) {
                const auto x=[&](unsigned j){return double(q[i+j].x)/q[i+j].w;};
                const auto y=[&](unsigned j){return double(q[i+j].y)/q[i+j].w;};
                const double area=(x(1)-x(0))*(y(2)-y(0))-(y(1)-y(0))*(x(2)-x(0));
                if(!(area<0)) return false;
            }
            return true;
        };
        glEnable(GL_CULL_FACE);
        glFrontFace(GL_CCW);
        cache::enabled=cache::indexed=true;
        Mat proj{};
        proj[0]=.97428f; proj[5]=1.73205f; proj[10]=-1.001f; proj[11]=-1; proj[14]=-4.002f;
        matrix(p,"uProj",proj);
        unsigned hidden=0, kept=0;
        std::vector<gpu::Vertex> stationary;
        for(unsigned trial=0;trial<55;++trial) {
            // Fail the first frame after the turn, settle and reuse, then
            // change live texels and finally disable face culling.
            const float angle=trial<48 ? .081f*trial : .56f;
            const float t=std::sin(angle),s=std::cos(angle);
            Mat view=identity;
            view[0]=view[10]=s; view[2]=t; view[8]=-t;
            view[12]=673*t-205*s; view[14]=-205*t-673*s;
            matrix(p,"uView",view);
            if(trial==51) {
                for(auto& value:light) value+=.75f;
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D,originalLight);
                glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,40,40,0,GL_RGBA,GL_FLOAT,light);
                glActiveTexture(GL_TEXTURE0);
            }
            if(trial==53) glDisable(GL_CULL_FACE);
            if(trial==54) { glEnable(GL_CULL_FACE); glFrontFace(GL_CW); }
            const auto draws=[&](bool ref) {
                std::vector<gpu::Vertex> all;
                record::draws.clear();
                barony::scene_check::reference=ref;
                render::beginWorldMasks();
                if(ref) CHECK(!render::world::batch.active);
                if(trial==5 && !ref) worker::stalled=true;
                for(unsigned i=0;i<40;++i) {
                    const auto& chunk=chunks[i];
                    glBindVertexArray(chunk.vao);
                    submit(chunk.indices);
                }
                render::endWorldMasks();
                worker::stalled=false;
                CHECK(!worker::held);
                for(const auto& draw:record::draws)
                    all.insert(all.end(),draw.vertices.begin(),draw.vertices.end());
                return all;
            };
            const auto full=draws(true);
            worker::failJob=trial==6 || trial==48;
            const unsigned jobs=worker::sent;
            cache::filteredRelights=cache::reusedChunks=0;
            const auto reduced=draws(false);
            CHECK(!(full.size()%6) && !(reduced.size()%6));
            if(!trial || trial==5 || trial==6 || trial==48 || trial>=53)
                CHECK(full.size()==reduced.size());
            if(trial>=50) CHECK(worker::sent==jobs);
            if(trial>=49 && trial<=52) CHECK(!reduced.empty() && reduced.size()<full.size());
            if(trial==49) stationary=reduced;
            if(trial==50 || trial==52) {
                CHECK(cache::reusedChunks>0 && reduced.size()==stationary.size());
                CHECK(!std::memcmp(reduced.data(),stationary.data(),reduced.size()*sizeof(gpu::Vertex)));
            }
            if(trial==51) {
                CHECK(cache::filteredRelights>0 && reduced.size()==stationary.size());
                unsigned changed=0;
                for(unsigned j=0;j<reduced.size();++j) {
                    CHECK(!std::memcmp(&reduced[j],&stationary[j],offsetof(gpu::Vertex,r)));
                    if(reduced[j].r!=stationary[j].r) ++changed;
                }
                CHECK(changed>100);
                std::fprintf(stderr,"PASS world mask relit=%u changed=%u without another job\n",
                             cache::filteredRelights,changed);
                stationary=reduced;
            }
            unsigned next=0;
            for(unsigned i=0;i<full.size();i+=6) {
                if(next<reduced.size() &&
                   !std::memcmp(&full[i],&reduced[next],sizeof(gpu::Vertex)*6)) {
                    next+=6;
                    ++kept;
                } else {
                    CHECK(invisible(&full[i]));
                    ++hidden;
                }
            }
            CHECK(next==reduced.size());
        }
        CHECK(hidden>1000 && kept>1000 && worker::consumed>10 && worker::sent==worker::consumed+1);
        glDisable(GL_CULL_FACE);
        glFrontFace(GL_CCW);
        std::fprintf(stderr,"PASS world mask retained=%u skipped=%u, with late and failed jobs\n",kept,hidden);
    }
#endif
    // At the clamped low edge the scalar path reads the second row
    // and column even though their weights are zero.
    {
        cache::Plan plan;
        float points[18]{},colors[18]{};
        const auto* data=reinterpret_cast<const unsigned char*>(points);
        const auto* rgb=reinterpret_cast<const unsigned char*>(colors);
        unsigned x,z,dx,dz;
        CHECK(plan.get(6,data,1,rgb,2));
        CHECK(plan.lightBounds(40,40,x,z,dx,dz) && !x && !z && dx==2 && dz==2);
        CHECK(plan.lightBounds(1,1,x,z,dx,dz) && !x && !z && dx==1 && dz==1);
    }
    // Compare both passes with the reference, including changed matrices,
    // positions crossing the eye plane and collisions in the clip cache.
    {
        namespace occl=barony::render::cover;
        cache::enabled=cache::indexed=true;
        cache::clipHits=cache::depthVertices=0;
        glEnable(GL_DEPTH_TEST);
        const auto draws=[&](bool depth,bool reference) {
            occl::world.reset(depth);
            record::draws.clear();
            barony::scene_check::reference=reference;
            for(auto& c:chunks) if(c.indices) {
                glBindVertexArray(c.vao);
                submit(c.indices);
            }
            CHECK(!record::draws.empty());
        };
        Mat view=identity,proj=identity;
        proj[11]=-1; proj[15]=0;
        view[8]=.7132f; view[10]=.612f; view[14]=-180;
        for(unsigned frame=0;frame<6;++frame) {
            if(frame%2) view[12]-=.125f;
            else proj[9]+=.049f;
            matrix(p,"uView",view);
            matrix(p,"uProj",proj);
            const auto before=cache::clipHits;
            draws(true,true);
            CHECK(cache::clipHits==before);
            const auto baseline=record::draws;
            draws(true,false);
            CHECK(cache::clipHits>before && cache::depthVertices==vertices*(frame+1));
            CHECK(baseline.size()==record::draws.size());
            for(size_t i=0;i<baseline.size();++i) {
                const auto& a=baseline[i].vertices;
                const auto& b=record::draws[i].vertices;
                CHECK(a.size()==b.size());
                for(size_t j=0;j<a.size();++j)
                    CHECK(!std::memcmp(&a[j],&b[j],4*sizeof(float)));
            }
            draws(false,true);
            const auto original=record::draws;
            draws(false,false);
            compare(original,record::draws);
        }
        CHECK(cache::clipHits>0);
        std::fprintf(stderr,"PASS world prepass XYZW vertices=%u shared clips=%u\n",
                     cache::depthVertices,cache::clipHits);
        // Two heights alias the same X/Z and two different X/Z positions
        // map to the same cache slot. A nonstandard Y must always miss.
        const auto id=mesh({32,16,64,576,16,32,32,-16,64,
                            32,48,64,32,0,64,32,16,64},
                           {0,0,0,1,1,0,0,1,1,1,1,0});
        attr(2,3,{1,1,1,.3f,1,1,1,1,1,1,1,1,0,0,0,.7f,.1f,.8f});
        for(unsigned frame=0;frame<4;++frame) {
            view[0]=frame%2 ? -.0f : .0f;
            matrix(p,"uView",view);
            record::draws.clear();
            barony::scene_check::reference=true;
            submit(6);
            const auto original=record::draws;
            record::draws.clear();
            barony::scene_check::reference=false;
            submit(6);
            compare(original,record::draws);
        }
        glDeleteVertexArrays(1,&id);
        glDisable(GL_DEPTH_TEST);
    }
    // Opposite edges clamp to different texels. Both heights at the
    // origin share a light sample but never share a clip with -0.
    {
        const auto id=mesh({0,16,0,0,-16,0,1280,16,0,
                            0,16,1280,1280,16,1280,-0.f,16,0},
                           {0,0,0,1,1,0,0,1,1,1,1,0});
        attr(2,3,std::vector<float>(18,1));
        record::draws.clear();
        barony::scene_check::reference=true;
        submit(6);
        const auto original=record::draws;
        record::draws.clear();
        barony::scene_check::reference=false;
        cache::direct=0;
        submit(6);
        CHECK(cache::direct==5);
        compare(original,record::draws);
        glDeleteVertexArrays(1,&id);
    }
    // Separate VAOs, heights and colors can reuse the same four samples.
    // Compare the actual output for every hit and invalidation.
    {
        const auto floor=mesh({32,-16,32,64,-16,32,64,-16,64,32,-16,32,64,-16,64,32,-16,64});
        attr(2,3,std::vector<float>(18,1));
        const auto ceiling=mesh({32,16,32,64,16,32,64,16,64,32,16,32,64,16,64,32,16,64});
        attr(2,3,std::vector<float>(18,.375f));
        auto verify=[&](GLuint vao,unsigned misses) {
            glBindVertexArray(vao);
            cache::lightMisses=0;
            record::draws.clear();
            barony::scene_check::reference=true;
            submit();
            const auto baseline=record::draws;
            record::draws.clear();
            barony::scene_check::reference=false;
            submit();
            CHECK(cache::lightMisses==misses);
            compare(baseline,record::draws);
        };
        auto upload=[&] {
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,40,40,0,GL_RGBA,GL_FLOAT,light);
        };
        const auto other=texture(1);
        upload(); verify(floor,4);
        verify(ceiling,0);
        upload(); verify(floor,0);
        light[4*(40+1)+1]+=1;
        upload(); verify(ceiling,4);
        verify(floor,0);
        color(p,"uLightColor",{0,.1f,0,0}); verify(ceiling,4);
        color(p,"uLightFactor",{.5f,0,.89f,1}); verify(floor,4);
        color(p,"uLightFactor",{.5f,-0.f,.89f,1}); verify(floor,4);
        color(p,"uLightColor",{0,0,0,0});
        color(p,"uLightFactor",{.5f,1,.89f,1});
        verify(floor,4);
        glBindTexture(GL_TEXTURE_2D,originalLight); verify(floor,4);
        glBindTexture(GL_TEXTURE_2D,other); verify(ceiling,4);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,40,40,0,GL_RGBA,GL_FLOAT,nullptr);
        verify(floor,4);
        glDeleteTextures(1,&other);
        CHECK(!cache::sampledLightmap);
        glBindTexture(GL_TEXTURE_2D,originalLight); verify(ceiling,4);
        glActiveTexture(GL_TEXTURE0);
        glDeleteVertexArrays(1,&floor);
        glDeleteVertexArrays(1,&ceiling);
        std::fprintf(stderr,"PASS world light reuse across VAOs, uploads, uniforms and replacement\n");
    }
    // A single differing component at the end of a second batch rules
    // out sharing, even if only a UV buffer was replaced.
    {
        std::vector<float> pos,uv,rgb;
        for(unsigned i=0;i<65;++i) {
            pos.insert(pos.end(),{32,16,64,64,16,64,64,16,96,32,16,64,64,16,96,32,16,96});
            uv.insert(uv.end(),{0,0,1,0,1,1,0,0,1,1,0,1});
            rgb.insert(rgb.end(),18,1.f);
        }
        const auto vao=mesh(pos,uv);
        attr(2,3,rgb);
        const auto verify=[&](unsigned expected) {
            record::draws.clear();
            record::indexedQuads=0;
            barony::scene_check::reference=true;
            submit(390);
            CHECK(!record::indexedQuads);
            const auto original=record::draws;
            barony::scene_check::reference=false;
            record::draws.clear();
            submit(390);
            CHECK(record::indexedQuads==expected);
            compare(original,record::draws);
        };
        verify(65);
        uv[2*387]=.5f; attr(1,2,uv); verify(0);
        uv[2*387]=0; attr(1,2,uv); verify(65);
        rgb[3*388+1]=.2f; attr(2,3,rgb); verify(0);
        rgb[3*388+1]=1; attr(2,3,rgb); verify(65);
        pos[3*387]=33; attr(0,3,pos); verify(0);
        pos[3*387]=32; attr(0,3,pos); verify(65);
        glDeleteVertexArrays(1,&vao);
    }
    CHECK(atlas::animations.add(1,cells,9));
    // Rebind UVs on a single plan, changing from static to animated and
    // back. Compare all vertices and biases against the Debug reference.
    {
        const auto id=mesh({32,0,32,32,32,64,32,0,32},{0,0,0,1,1,0});
        attr(2,3,{1,.7f,.4f,.3f,.1f,.8f,1,.7f,.4f});
        cache::enabled=cache::indexed=true;
        for(bool animated:{false,true,false}) {
            attr(1,2,{animated?-2.f:0.f,0,0,1,1,0});
            cache::direct=0;
            record::draws.clear();
            barony::scene_check::reference=true;
            submit(3);
            CHECK(!cache::direct);
            auto original=record::draws;
            record::draws.clear();
            barony::scene_check::reference=false;
            submit(3);
            CHECK(cache::direct==(animated ? 0u : 2u));
            compare(original,record::draws);
        }
        glDeleteVertexArrays(1,&id);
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
    const auto vao=mesh(xyz,uv);
    attr(2,3,rgb);
    record::draws.clear();
    cache::enabled=false;
    glDrawArrays(GL_TRIANGLES,4,392);
    auto reference=record::draws;
    CHECK(reference.size()==2 && reference.back().vertices.size()==6);
    record::draws.clear();
    cache::enabled=true;
    cache::indexed=true;
    glDrawArrays(GL_TRIANGLES,4,392);
    compare(reference,record::draws);
    const auto used=cache::bytes;
    const auto builds=cache::builds;
    auto verify=[&]() {
        record::draws.clear();
        cache::enabled=false;
        submit(396);
        auto original=record::draws;
        CHECK(original.size()==2 && original.back().vertices.size()==12);
        record::draws.clear();
        cache::enabled=true;
        submit(396);
        compare(original,record::draws);
    };
    cache::failAllocation=true;
    verify();
    cache::failAllocation=false;
    verify();
    CHECK(cache::bytes==used && cache::builds==builds);
    // glBufferData can replace data with identical length in the same
    // allocation. Attribute rebinding also invalidates corner identity.
    glBufferData(GL_ARRAY_BUFFER,rgb.size()*sizeof(float),rgb.data(),GL_DYNAMIC_DRAW);
    verify();
    CHECK(cache::builds==builds+1 && cache::bytes==used+396*2);
    rgb[3*4]=.33f;
    glBufferData(GL_ARRAY_BUFFER,rgb.size()*sizeof(float),rgb.data(),GL_DYNAMIC_DRAW);
    verify();
    CHECK(cache::builds==builds+2);
    xyz[3*5]=47;
    attr(0,3,xyz);
    verify();
    CHECK(cache::builds==builds+3);
    uv[2*6]=.125f;
    attr(1,2,uv);
    verify();
    CHECK(cache::builds==builds+3);
    // Check changed factors with the same plan and VAO, nonmatching
    // texture dimensions, grid collisions, edges and fractional positions.
    color(p,"uLightFactor",{.75f,.24f,1.2f,.8f});
    color(p,"uLightColor",{.13f,0,.33f,.2f});
    verify();
    const float scaled[]{49,41};
    glUniform2fv(p.uniform("uMapDims"),1,scaled);
    verify();
    glUniform2fv(p.uniform("uMapDims"),1,dims);
    for(unsigned i=0;i<397;++i) {
        constexpr float points[]={1,33,0,40,.5f,128};
        xyz[3*i]=32*points[i%6];
        xyz[3*i+1]=float(i);
    }
    attr(0,3,xyz);
    verify();
    CHECK(cache::builds==builds+4);
    glDeleteVertexArrays(1,&vao);
    CHECK(cache::bytes==used);
    {
        // Exercise the global limit with many distinct VAOs.
        std::array<cache::Plan,180> plans;
        unsigned accepted=0;
        const auto* pos=reinterpret_cast<const unsigned char*>(xyz.data());
        const auto* colors=reinterpret_cast<const unsigned char*>(rgb.data());
        for(auto& entry:plans) {
            if(entry.get(396,pos,1,colors,2)) ++accepted;
            CHECK(cache::bytes<=cache::budget);
        }
        CHECK(accepted && accepted<plans.size());
        CHECK(cache::budget-cache::bytes<396*2);
    }
    CHECK(cache::bytes==used);
    std::fprintf(stderr,"PASS world plan revision, UV, flush, allocation failure and quota\n");
    cache::enabled=false;
    atlas::animations.clear();
}
