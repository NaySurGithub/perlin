#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/entity/SignPlacement.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
int main() {
    constexpr double pi = 3.14159265358979323846;
    for (int k = -32; k < 48; ++k) {
        const int direction = (k % 16 + 16) % 16;
        const int m = static_cast<int>(std::nearbyint(direction / 4.0));
        const double element = (direction - 4 * m) * pi / 8;
        const double state = -m * pi / 2;
        const double yaw = perlin::SignModelYaw(k) * pi / 180;
        // Modelgen rotates the sign board and its local text axes in the
        // opposite convention to Placement::Rotate. Compare both axes.
        assert(std::abs(std::cos(yaw) - std::cos(element + state)) < 1e-8);
        assert(std::abs(std::sin(yaw) + std::sin(element + state)) < 1e-8);
        assert(perlin::SignModelYawSteps(k) >= 0 && perlin::SignModelYawSteps(k) < 16);
    }
    std::puts("80 sign rotations match baked blockstate + element rotation");
}
