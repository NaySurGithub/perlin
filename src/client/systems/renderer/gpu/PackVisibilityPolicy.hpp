#pragma once
#include <cstdint>

namespace perlin::gpu {
    // Stock CPU cave/face rejection cannot account for programmable position or
    // lighting. Keep frustum rejection only if the pack requests it, with a
    // margin for displaced vertices at section boundaries.
    inline constexpr float kPackFrustumMargin = 2.0f;
    template<class Frustum>
    Frustum PackTerrainFrustum(Frustum frustum, bool enabled) {
        for (auto& plane : frustum.planes) {
            if (!enabled) {
                for (float& value : plane)
                    value = 0.0f;
            } else {
                plane[3] += kPackFrustumMargin;
            }
        }
        return frustum;
    }

    // Only cache the CPU draw ranges, not the contents of the shadow targets.
    // Programmable full passes include every resident mesh regardless of the camera.
    struct PackShadowRunCache {
        uint64_t meshEpoch = 0;
        bool translucent = false;
        bool valid = false;
        bool Matches(bool programmable, bool partial, uint64_t epoch, bool includeTranslucent) const {
            return valid && programmable && !partial && meshEpoch == epoch &&
                   translucent == includeTranslucent;
        }
        void Remember(bool programmable, bool partial, uint64_t epoch, bool includeTranslucent) {
            valid = programmable && !partial;
            meshEpoch = epoch;
            translucent = includeTranslucent;
        }
        void Clear() { valid = false; }
    };

    constexpr bool PackViewShadowCull(bool programmable, bool requested, bool viewValid) {
        return !programmable && requested && viewValid;
    }
}
