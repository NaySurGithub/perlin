#pragma once
#include <string>

namespace perlin::gpu::pack_detail {
        enum SamplerId : int {
            SPointClamp,
            SLinearClamp,
            SLinearRepeat,
            SPointRepeat,
            SAtlas,
            SCompareLinear,
            SComparePoint,
            SCount
        };

        struct QuadVertex {
            float x, y, z, u, v;
        };
void PatchShadowResolution(std::string& text, int res);
std::string CanonicalSamplerName(const std::string& name);

}
