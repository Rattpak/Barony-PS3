void loadingSpinner()
{
    using Cache = render::SpinnerCache;
    Cache cache;
    const std::string prefix = "images/ui/LoadingScreen/boulder";
    for (auto suffix : {".png","00.png","09.png","30.png","90.png","x.png",
                        "2q.png","-1.png","5.PNG","29.pngx","2.png/","100.png"})
        CHECK(Cache::index(prefix + suffix) == Cache::count);
    CHECK(Cache::index("") == Cache::count);
    CHECK(Cache::index("#" + prefix + "3.png") == Cache::count);
    CHECK(Cache::index("*" + prefix + "3.png") == Cache::count);

    auto p = shader("2D image shader");
    color(p,"uColor",white);
    mesh();
    gpu::Stats memory{};
    memory.localCapacity = 245366784;
    memory.localBytes = 98u*1024*1024;
    GLuint wrong = image();
    CHECK(!cache.retain(0,wrong,memory));
    glDeleteTextures(1,&wrong);
    render::Bytes source(Cache::bytes);
    for (unsigned j=0; j<source.size(); ++j) source[j]=uint8_t(j*91);
    source[3]=0;
    auto make = [&] {
        const auto id = texture();
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,480,480,0,GL_RGBA,GL_UNSIGNED_BYTE,source.data());
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        return id;
    };
    const auto baseline = make();
    submit();
    const auto normal = last();
    CHECK(record::image(normal.state.texture).bytes==source);
    glDeleteTextures(1,&baseline);
    std::array<GLuint,Cache::count> ids;
    for (unsigned i=0; i<Cache::count; ++i) {
        CHECK(Cache::index(prefix+std::to_string(i)+".png")==i);
        const GLuint id = ids[i] = make();
        if (!i) {
            CHECK(!cache.retain(i,0,memory) && !cache.retain(Cache::count,id,memory));
            auto tight = memory;
            tight.localCapacity = tight.localBytes + Cache::reserve + Cache::bytes - 1;
            CHECK(!cache.retain(i,id,tight));
            tight.localCapacity = tight.localBytes-1;
            CHECK(!cache.retain(i,id,tight));
            record::failUpload=true;
            CHECK(!cache.retain(i,id,memory));
            record::failUpload=false;
            CHECK(!cache.live && render::findTexture(id)->rgba==source);
        }
        CHECK(cache.retain(i,id,memory) && cache.live==i+1);
        memory.localBytes+=Cache::bytes;
        auto* t = render::findTexture(id);
        CHECK(t && t->device && t->rgba.empty() && !t->dirty);
        CHECK(t->alpha.size()==480*60 && !(t->alpha[0]&1));
        CHECK(!cache.retain(i,id,memory));
        CHECK(!cache.noteDraw(id));
        submit();
        const auto& draw = last();
        CHECK(draw.state.linear==normal.state.linear && draw.state.repeat==normal.state.repeat);
        CHECK(draw.vertices.size()==normal.vertices.size());
        CHECK(!std::memcmp(draw.vertices.data(),normal.vertices.data(),draw.vertices.size()*sizeof(gpu::Vertex)));
        CHECK(record::image(draw.state.texture).bytes==source);
    }
    CHECK(memory.localCapacity-memory.localBytes > Cache::reserve);
    for (auto id : ids) {
        glBindTexture(GL_TEXTURE_2D,id);
        cache.noteDraw(id);
        submit();
        CHECK(record::image(last().state.texture).bytes==source);
    }
    CHECK(cache.reused==30 && record::uploads==31);
    // CPU restoration hands texture ownership back to the ordinary LRU.
    CHECK(cache.detach(ids.back()) && !cache.detach(ids.back()));
    submit();
    CHECK(record::uploads==31 && render::findTexture(ids.back())->device==last().state.texture);
    for (auto id : ids) {
        cache.detach(id);
        glDeleteTextures(1,&id);
    }
    CHECK(!cache.live && record::images.empty() && record::releases==31);
    std::fprintf(stderr,"PASS loading spinner dimensions, RSX reserve, 30 exact uploads, reuse and cleanup\n");
}
