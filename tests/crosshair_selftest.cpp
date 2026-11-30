#include "client/ui/Crosshair.hpp"

#include <cstdio>

int main() {
    using perlin::ui::CrosshairRect;
    const auto standard = CrosshairRect(160.0f, 120.0f, 1);
    const auto scaled = CrosshairRect(160.0f, 120.0f, 3);
    const auto odd = CrosshairRect(160.5f, 120.5f, 2);
    const auto shifted = CrosshairRect(158.75f, 124.25f, 1);
    if (standard.x != 152 || standard.y != 112 || standard.size != 16 ||
        scaled.x != 456 || scaled.y != 336 || scaled.size != 48 ||
        odd.x != 304 || odd.y != 224 || odd.size != 32 ||
        shifted.x != 150 || shifted.y != 116 || shifted.size != 16) {
        std::fputs("Unexpected Bedrock crosshair bounds\n", stderr);
        return 1;
    }
    return 0;
}
