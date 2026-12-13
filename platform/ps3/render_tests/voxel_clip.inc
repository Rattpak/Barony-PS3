// The test model is a unit cube centered at (0,1,0) before centering.
void voxelClip(Shader& p,unsigned vao,Mat centered)
{
    auto visible=[&](const Mat& model,const Mat& view,const Mat& proj) {
        matrix(p,"uModel",model); matrix(p,"uView",view); matrix(p,"uProj",proj);
        const auto n=record::model.calls;
        const auto fallback=record::draws.size();
        submit(36);
        CHECK(record::draws.size()==fallback);
        return record::model.calls==n+1;
    };
#ifdef BARONY_PS3_DEBUG_PROFILE
    render::profileFrame(73,false);
#endif
    for (int axis=0;axis<3;++axis) for (float sign : {-1.f,1.f}) {
        auto m=centered;
        m[12+axis]+=sign*1.5f;
        CHECK(visible(m,identity,identity)); // touches the plane
        m[12+axis]+=sign*1.e-6f;
        CHECK(visible(m,identity,identity)); // inclusive numerical margin
        m[12+axis]+=sign*.125f;
        CHECK(!visible(m,identity,identity));
    }
#ifdef BARONY_PS3_DEBUG_PROFILE
    render::profileFrame(74,false);
    const auto& msg=barony::platform::message;
    CHECK(msg.find(" v=12,432,")!=std::string::npos && msg.find(" culled=6,216")!=std::string::npos);
#endif
    auto wide=centered, eye=identity;
    wide[0]=-8; // neither end lies within the frustum
    CHECK(visible(wide,identity,identity));
    eye[11]=3;
    CHECK(visible(centered,identity,eye));
    eye[15]=-4;
    CHECK(!visible(centered,identity,eye));
    eye[0]=std::numeric_limits<float>::quiet_NaN();
    CHECK(visible(centered,identity,eye)); // indeterminate bounds must fail open

    // Verify every rejection against every expanded vertex, independent of
    // the bounds cache. A single plane must exclude the entire primitive set.
    auto mul=[](const Mat& m,Color v) {
        Color out{};
        for(int r=0;r<4;++r) for(int c=0;c<4;++c) out[r]+=m[c*4+r]*v[c];
        return out;
    };
    const auto cube=voxel::lookup(vao);
    unsigned rejected=0;
    for (int i=0;i<2048;++i) {
        auto m=centered, v=identity, pmat=identity;
        m[0]=(i&1)?-.5f:1.f;
        m[12]=float((i*43)%41-20)*.25f;
        m[13]+=float((i*23)%29-14)*.25f;
        m[14]=float((i*11)%17-8)*.25f;
        v[0]=v[5]=.8f; v[1]=.6f; v[4]=-.6f;
        pmat[11]=(i&2)?-.6f:.3f;
        if (visible(m,v,pmat)) continue;
        ++rejected;
        unsigned common=63;
        for(unsigned j=0;j<cube.vertexCount();++j) {
            const auto a=cube.vertex(j);
            const auto q=mul(pmat,mul(v,mul(m,{a.x,a.y,a.z,1})));
            unsigned outside=0;
            for(int k=0;k<3;++k) {
                if(q[k]<-q[3]) outside|=1u<<(2*k);
                if(q[k]> q[3]) outside|=2u<<(2*k);
            }
            common&=outside;
        }
        CHECK(common);
    }
    CHECK(rejected>1000 && rejected<2048);
    std::printf("PASS voxel frustum, six planes, eye crossing, reflection, %u of 2048 rejected\n",rejected);
    matrix(p,"uView",identity); matrix(p,"uProj",identity);
}
