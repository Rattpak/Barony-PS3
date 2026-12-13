#include "../eye.hpp"
#include <cstdio>
#include <limits>

// Minimal actor declarations for the real allowlist and camera checks.
constexpr int MAXPLAYERS = 4, OVERDRAW = 0, REALCOLORS = 1;
struct view_t {} cameras[MAXPLAYERS];
struct Entity {
    void (*behavior)(Entity*) = nullptr;
    bool flags[1]{};
    int skill[12]{};
};
void actHudWeapon(Entity*) {}
void actHudArm(Entity*) {}
void actHudShield(Entity*) {}
void actHudAdditional(Entity*) {}
void actHudAdditional2(Entity*) {}
void actHudArrowModel(Entity*) {}
void actLeftHandMagic(Entity*) {}
void actRightHandMagic(Entity*) {}
void actMagicRangefinder(Entity*) {}
void actGib(Entity*) {}
#include "../../held_model.hpp"

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL eye line=%d\n", __LINE__); return 1; } } while (false)
int main()
{
    using namespace barony::gpu::detail;
    const float pixels[16] = { .824f,.730f,.771f,1, 0,0,0,1, 0,0,0,1, 1.2f,1.2f,1.2f,1 };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float* dark = eyeTile(pixels,16,2,2,.5,.25);
    const float* bright = eyeTile(pixels,16,2,2,1.2,1.7);
    CHECK(dark == pixels && bright == pixels+12);
    CHECK(eyeTile(pixels,16,2,2,1.9,.8) == pixels+4);
    CHECK(!eyeTile(pixels,15,2,2,1.5,1.5) && !eyeTile(nullptr,16,2,2,0,0));
    CHECK(!eyeTile(pixels,16,0,2,0,0) && !eyeTile(pixels,16,2,0,0,0));
    CHECK(!eyeTile(pixels,16,2,2,nan,0) && !eyeTile(pixels,16,2,2,2,1));
    CHECK(!eyeTile(pixels,16,2,2,1,-.1) && !eyeTile(pixels,16,2,2,1,2));

    Eye first, second, sparse;
    unsigned prev = 0, reports = 0;
    for (unsigned i=0; i<=100; ++i) {
        const auto tick = 700+i;
        const auto x = first.sample(56,1,false,tick,50,false,dark);
        const auto y = second.sample(56,1,false,tick,50,false,bright);
        reports += first.report;
        CHECK(x >= prev && x >= y && x <= 1024);
        CHECK(first.sample(56,1,false,tick,50,false,dark) == x && !first.report);
        if (i%5==0) CHECK(sparse.sample(56,1,false,tick,50,false,dark) == x);
        if (i==0) CHECK(x==512);
        if (i==23) CHECK(x==627);
        if (i==28) CHECK(x==660);
        if (i>=63) CHECK(x==1024 && y==711);
        prev=x;
    }
    CHECK(reports==3);
    CHECK(first.sample(57,1,false,810,50,false,dark)==512);
    CHECK(first.sample(57,1,false,910,50,false,dark)==533);
    CHECK(first.sample(57,1,false,960,50,true,dark)==533);
    CHECK(first.sample(57,1,false,961,50,false,dark)==538);
    CHECK(first.sample(57,2,false,962,50,false,dark)==512);
    CHECK(first.sample(57,2,false,963,50,false,dark)>512);
    CHECK(first.sample(57,2,true,964,50,false,dark)==512);
    CHECK(first.sample(57,2,true,965,50,false,dark)>512);
    CHECK(first.sample(57,2,true,1,50,false,dark)==512);
    const float invalid[3] = {nan,0,0};
    CHECK(first.sample(58,2,true,2,50,false,invalid)==1024 && first.seed==57);
    CHECK(first.sample(58,2,true,2,50,false,nullptr)==1024 && first.seed==57);
    CHECK(first.sample(58,2,true,2,0,false,dark)==1024 && first.seed==57);
    CHECK(eyeWidth(511,0,1)==1024 && eyeWidth(1025,0,1)==1024);
    CHECK(eyeWidth(627,0,.1f)==1024 && eyeWidth(627,.1f,.2f)==1024);
    CHECK(eyeWidth(627,0,.6f)==1024 && eyeWidth(627,0,1)==627);
    std::puts("PASS camera isolation, bounds, pause, cadence, floor reset and overlay ranges");

    barony::render::HeldView view;
    Entity held;
    held.flags[OVERDRAW] = true;
    held.behavior = &actHudWeapon;
    for (unsigned bits=0; bits<32; ++bits) {
        const bool trial=bits&1, enabled=bits&2, world=bits&4, menu=bits&8, split=bits&16;
        view.begin(trial, enabled, 1, world, menu, split);
        CHECK(view.allows(cameras, held, REALCOLORS, false) == (bits == 7));
    }
    for (int which : {-1, 0, MAXPLAYERS+1}) {
        view.begin(true,true,which,true,false,false);
        CHECK(!view.allows(cameras,held,REALCOLORS,false));
    }
    view.begin(true,true,2,true,false,false);
    CHECK(!view.allows(cameras+1,held,REALCOLORS,false)); // wrong owner
    held.skill[11]=1;
    CHECK(!view.allows(cameras,held,REALCOLORS,false)); // wrong camera
    CHECK(!view.allows(cameras+1,held,REALCOLORS,true)); // selection
    CHECK(!view.allows(cameras+1,held,0,false));
    held.flags[OVERDRAW]=false;
    CHECK(!view.allows(cameras+1,held,REALCOLORS,false));
    held.flags[OVERDRAW]=true;
    for (auto fn : {actHudWeapon,actHudArm}) {
        held.behavior=fn;
        CHECK(view.allows(cameras+1,held,REALCOLORS,false));
    }
    held.skill[11]=0;
    for (auto fn : {actHudShield,actHudAdditional,actHudAdditional2,actHudArrowModel,
                    actLeftHandMagic,actRightHandMagic}) {
        held.behavior=fn;
        held.skill[2]=0;
        CHECK(!view.allows(cameras+1,held,REALCOLORS,false));
        held.skill[2]=1;
        CHECK(view.allows(cameras+1,held,REALCOLORS,false));
    }
    held.skill[11]=1;
    for (auto fn : {actGib,actMagicRangefinder}) {
        held.behavior=fn;
        CHECK(!view.allows(cameras+1,held,REALCOLORS,false));
    }
    held.behavior=&actHudWeapon;
    {
        HeldDraw scope(view.allows(cameras+1,held,REALCOLORS,false));
        CHECK(eyeWidth(627,0,.1f)==627 && eyeWidth(627,0,1)==627);
        CHECK(eyeWidth(511,0,.1f)==1024 && eyeWidth(1025,0,.1f)==1024);
        for (float z : {.49f,.5f,.6f,.98f}) CHECK(eyeWidth(627,0,z)==1024);
        CHECK(eyeWidth(627,.1f,.2f)==1024);
        {
            HeldDraw unrelated(false);
            CHECK(eyeWidth(627,0,.1f)==1024);
        }
        CHECK(eyeWidth(627,0,.1f)==627);
    }
    CHECK(eyeWidth(627,0,.1f)==1024);
    view.end();
    CHECK(!view.allows(cameras+1,held,REALCOLORS,false));
    std::puts("PASS held markers, owner, actor, split, menu, selection, labels and scope restoration");

    // A normalized nearest sample in [0,1] addresses floor(x * width),
    // clamped to the last texel. Every width keeps the full 4096-byte pitch.
    for (unsigned width=512; width<=1024; ++width) {
        unsigned last=0;
        for (unsigned j=0; j<=4096; ++j) {
            const auto i = std::min(width-1, j*width/4096);
            CHECK(i<width && (i+1)*4<=4096);
            const auto actual = toneEntry(i)&255;
            const double reference = std::pow(1.-std::exp(-(j/4096.)*(4.*width/1024)), 1./.75);
            CHECK(actual>=last && std::abs(int(actual)-int(reference*255.+.5))<=1);
            last=actual;
        }
    }
    std::puts("PASS 513 normalized sampler widths, 4097 inputs each within one code value");
}
