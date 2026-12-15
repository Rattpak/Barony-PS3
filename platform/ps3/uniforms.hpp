#pragma once

namespace barony::render {
enum Uniform {
    Proj, View, Model, Section, Remap, Matrix0, Matrix1,
    Color, Factor, Light, Add, Camera, FogColor, FogDistance, MapDims, Dither,
    Scroll, Brightness, Gamma, Exposure, Tex, Textures, Lightmap, Texturemap,
    Angle1, Angle2, Radius1, Radius2, Inner, Outer, Ticks, Count
};

namespace uniforms {
inline constexpr const char* fields[]={
    "uProj","uView","uModel","uSection","uColorRemap","uMatrix0","uMatrix1",
    "uColor","uLightFactor","uLightColor","uColorAdd","uCameraPos","uFogColor",
    "uFogDistance","uMapDims","uDitherAmount","uScroll","uBrightness","uGamma",
    "uExposure","uTexture","uTextures","uLightmap","uTexturemap","uAngle1",
    "uAngle2","uRadius1","uRadius2","uInnerColor","uOuterColor","uTicks"
};
static_assert(sizeof(fields)/sizeof(fields[0])==Count);

// The precompiled programs share one set of names. These weights give each
// a distinct slot. Verify the table when it changes and check the entire
// string on lookup, including for unknown names with a matching hash.
constexpr unsigned bucket(const char* name, unsigned size) {
    return (size + 11u*unsigned(name[1]) + 16u*unsigned(name[2])
            + 2u*unsigned(name[size-1])) % 64u;
}
struct Locations {
    unsigned char slots[64]{};
    constexpr Locations() {
        for(unsigned i=0;i<Count;++i)
            slots[bucket(fields[i],__builtin_strlen(fields[i]))]=i+1;
    }
};
inline constexpr Locations locations{};

constexpr int location(const char* key) {
    if(!key) return -1;
    const auto n=__builtin_strlen(key);
    if(n<3) return -1;
    const int slot=locations.slots[bucket(key,n)]-1;
    return slot>=0 && !__builtin_strcmp(key,fields[slot]) ? slot : -1;
}
constexpr bool valid() {
    for(int i=0;i<Count;++i) if(location(fields[i])!=i) return false;
    return true;
}
static_assert(valid(),"Update uniform hash for the new shader names");
} // namespace uniforms
} // namespace barony::render
