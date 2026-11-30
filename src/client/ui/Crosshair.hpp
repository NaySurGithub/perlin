#pragma once

#include <cmath>

namespace perlin::ui {
    inline constexpr int kCrosshairSize = 16;

    struct CrosshairBounds {
        float x, y, size;
    };

    inline CrosshairBounds CrosshairRect(float centerX, float centerY, int scale) {
        constexpr float halfSize = kCrosshairSize * 0.5f;
        return {std::trunc(centerX - halfSize) * scale, std::trunc(centerY - halfSize) * scale,
                static_cast<float>(kCrosshairSize * scale)};
    }
}
