#pragma once

#include "../../../platform/ps3/pad/controller.hpp"

namespace HostScenario {
// These pointers refer to the harness ports for the lifetime of a run.
// Compare the active SDL objects, never device indices that can move on
// disconnect. A physical controller remains on the ordinary detection path.
struct TestPads {
    const barony::pad::Port *first = nullptr, *second = nullptr;
    bool owns(SDL_GameController* controller) const {
        return controller && ((first && first->matches(controller)) ||
                              (second && second->matches(controller)));
    }
    SDL_GameControllerType type(SDL_GameController* controller, int index) const {
        return owns(controller) ? SDL_CONTROLLER_TYPE_VIRTUAL : SDL_GameControllerTypeForIndex(index);
    }
};
inline TestPads testPads;
}
