#include "client/systems/player/PlayerCorrectionOffset.hpp"

#include <cmath>
#include <cstdio>

int main() {
    perlin::PlayerCorrectionOffset offset;
    offset.Correct({0, -0.465164, 0}, {0, -0.234635, 0}, {0, -0.0784, 0});
    if (std::abs(offset.Sample(0.0).y + 0.234635) > 1e-8 ||
        std::abs(offset.Sample(1.0).y + 0.465164) > 1e-8) {
        std::fputs("Wrong correction offsets at the retained frame endpoints\n", stderr);
        return 1;
    }
    for (int tick = 0; tick < 4; ++tick)
        offset.Tick();
    if (offset.Sample(0.0).y != 0 || offset.Sample(1.0).y != 0) {
        std::fputs("A SkyWars-sized correction should settle within four ticks\n", stderr);
        return 1;
    }

    offset.Correct({0, 8, 0}, {0, 6, 0}, {0, -0.08, 0});
    if (offset.Sample(0.0).y != 4 || offset.Sample(1.0).y != 4) {
        std::fputs("Large presentation offsets should be bounded\n", stderr);
        return 1;
    }
    return 0;
}
