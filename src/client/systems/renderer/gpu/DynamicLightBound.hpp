#pragma once

#include <algorithm>
#include <cmath>

namespace perlin::gpu {
    // The attenuation in every terrain shader is nonnegative. A light cannot
    // contribute more than its source level, even at the source position.
    inline float DynamicLightUpperBytes(const float (&lights)[8][4], int count) noexcept {
        float level = 0.0f;
        for (int i = 0; i < std::clamp(count, 0, 8); ++i) {
            if (!std::isfinite(lights[i][3]))
                return 240.0f;
            level = std::max(level, lights[i][3]);
        }
        return std::min(level, 15.0f) * 16.0f;
    }
}
