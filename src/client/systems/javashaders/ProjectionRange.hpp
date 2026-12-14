#pragma once

#include <cmath>

namespace perlin::jshader {
    struct ProjectionRange {
        float nearPlane, farPlane;
    };

    inline ProjectionRange PackProjectionRange(float cameraNear, float cameraFar, float c, float d) {
        if (std::isfinite(cameraNear) && std::isfinite(cameraFar) && cameraNear > 0 && cameraFar > cameraNear)
            return {cameraNear, cameraFar};
        // GL perspective matrix fallback for callers that lack camera metadata.
        if (std::isfinite(c) && std::isfinite(d) && c < -1.0f) {
            const float nearPlane = d / (c - 1.0f);
            const float farPlane = d / (c + 1.0f);
            if (std::isfinite(nearPlane) && std::isfinite(farPlane) && nearPlane > 0 && farPlane > nearPlane)
                return {nearPlane, farPlane};
        }
        return {0.05f, 1024.0f};
    }
}
