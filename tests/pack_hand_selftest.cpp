#include "client/systems/renderer/gpu/PackHandPolicy.hpp"
#include <array>
#include <cstdio>
using namespace perlin::gpu;
int main() {
    std::array<uint8_t, 24> pixels{};
    pixels[3] = 255;
    pixels[15] = 255;
    for (int a = 0; a < 256; ++a) {
        pixels[7] = static_cast<uint8_t>(a);
        if (PackBinaryAlpha(pixels.data(), 2, 2, 12) != (a == 0 || a == 255)) return 1;
    }
    for (int mask = 0; mask < 16; ++mask)
        for (int blend = 0; blend < 3; ++blend)
            if (PackOpaqueHand(mask & 1, blend, mask & 2, mask & 4, mask & 8) !=
                (mask == 9 && blend == 1)) return 1;
    // A solid arm may share a texture with a translucent sleeve, while an
    // actual translucent held item must stay in the late pass.
    for (int mask = 0; mask < 16; ++mask)
        for (int blend = 0; blend < 3; ++blend)
            if (PackOpaqueHand(mask & 1, blend, mask & 2, mask & 4, mask & 8, true) !=
                ((mask & 14) == 8 && blend == 1)) return 1;
    std::puts("hand alpha and blend policy passed");
}
