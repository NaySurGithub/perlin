#pragma once

namespace perlin {
    // Match tools/modelgen/modelgen.py: blockstate rotations use Ry(-y),
    // element rotations Ry(+angle). Python round uses ties to even.
    constexpr int SignModelYawSteps(int direction) {
        const int k = (direction % 16 + 16) % 16;
        const int q = k / 4;
        const int r = k % 4;
        const int m = q + (r > 2 || (r == 2 && q % 2) ? 1 : 0);
        return (8 * m - k + 16) % 16;
    }
    constexpr float SignModelYaw(int direction) { return 22.5f * SignModelYawSteps(direction); }
}
