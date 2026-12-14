#pragma once

namespace perlin::mesh_detail {
    // One small normal-axis displacement, with no expansion of the quad edges.
    // Grass/other cutout overlays otherwise compete for the exact same depth as
    // the base face, particularly across different shader-pack vertex programs.
    inline constexpr float kOverlayDepthOffset = 1.0f / 512.0f;
    inline void OffsetOverlayFace(const float (*face)[3], const int normal[3], float (&out)[4][3]) {
        for (int i = 0; i < 4; ++i)
            for (int axis = 0; axis < 3; ++axis)
                out[i][axis] = face[i][axis] + normal[axis] * kOverlayDepthOffset;
    }
}
