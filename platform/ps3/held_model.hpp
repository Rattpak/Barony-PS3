#pragma once

#ifndef NDEBUG
// Include after Barony's camera, actor and behavior declarations.
namespace barony::render {

struct HeldView {
    int player = -1;

    void begin(bool eye, bool held, int which, bool world, bool menu, bool split)
    {
        player = eye && held && world && !menu && !split && which > 0 && which <= MAXPLAYERS
            ? which - 1 : -1;
    }

    void end() { player = -1; }

    bool allows(const view_t* camera, const Entity& entity, int mode, bool picking) const
    {
        if (player < 0 || camera != &cameras[player] || mode != REALCOLORS || picking ||
            !entity.flags[OVERDRAW]) return false;
        // Match the ownership fields in drawEntities3D. Deliberately exclude
        // gibs, particles, telepathy, follower markers and the rangefinder.
        const auto behavior = entity.behavior;
        if (behavior == &actHudWeapon || behavior == &actHudArm)
            return entity.skill[11] == player;
        if (behavior == &actHudShield || behavior == &actHudAdditional ||
            behavior == &actHudAdditional2 || behavior == &actHudArrowModel ||
            behavior == &actLeftHandMagic || behavior == &actRightHandMagic)
            return entity.skill[2] == player;
        return false;
    }
};

} // namespace barony::render
#endif
