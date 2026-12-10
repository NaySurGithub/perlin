#pragma once

namespace perlin::gpu {
    constexpr float DepthClearValue(bool reversed) noexcept {
        return reversed ? 0.0f : 1.0f;
    }

    // Older Conduit checkouts do not expose an optimized depth clear value.
    // The actual depth clear is unchanged on those versions.
    template <class TextureDesc>
    constexpr void SetOptimizedDepthClear(TextureDesc& desc, bool reversed) noexcept {
        if constexpr (requires { desc.optimized_depth_clear = 0.0f; })
            desc.optimized_depth_clear = DepthClearValue(reversed);
    }
}
