#pragma once
namespace perlin::java {
    struct BorderBounds {
        double minX = 0, minZ = 0, maxX = 0, maxZ = 0;
        bool active = false;
        bool Contains(double x, double z) const {
            return !active || (x > minX && x < maxX && z > minZ && z < maxZ);
        }
        // World.isInsideBorder uses one-block hysteresis on the entity's previous state.
        bool ContainsForCollision(double x, double z, bool wasOutside) const {
            if (!active)
                return true;
            const double inset = wasOutside ? 1.0 : -1.0;
            return x > minX + inset && x < maxX - inset && z > minZ + inset && z < maxZ - inset;
        }
        bool ContainsCell(int x, int z) const {
            return !active || (x + 1.0 > minX && x < maxX && z + 1.0 > minZ && z < maxZ);
        }
    };
}
