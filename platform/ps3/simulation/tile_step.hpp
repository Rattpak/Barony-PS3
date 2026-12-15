#pragma once

namespace barony::simulation {
// Keep the original position in floating-point registers across the
// behavior call. Most entities do not move during their own callback.
struct TileStep {
    double x, y;

    bool crossed(double newX, double newY) const {
        if (x == newX && y == newY) return false;

        // Truncate before shifting, including for negative coordinates.
        // Tile -1 on either old axis disables updates in the game loop.
        const int oldX = static_cast<int>(x) >> 4;
        const int oldY = static_cast<int>(y) >> 4;
        return oldX != -1 && oldY != -1 &&
            (oldX != (static_cast<int>(newX) >> 4) || oldY != (static_cast<int>(newY) >> 4));
    }
};
}
