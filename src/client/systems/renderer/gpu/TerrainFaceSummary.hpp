#pragma once
#include <cstdint>
#include <span>

namespace perlin::gpu {
    inline constexpr uint32_t kFaceSummaryLimit = 0xFFFFFFu;
    inline constexpr uint32_t TerrainFaceSummary(std::span<const uint32_t, 7> faces, bool lod) noexcept {
        uint64_t total = 0;
        uint32_t mask = 0;
        for (uint32_t i = 0; i < faces.size(); ++i) {
            total += faces[i];
            if (faces[i]) mask |= 1u << i;
        }
        // Zero total is also the legacy/oversized sentinel. The shader can
        // always recompute the runs from faces in that case.
        return (lod ? 1u : 0u) | (mask << 1u) |
               (total <= kFaceSummaryLimit ? static_cast<uint32_t>(total) << 8u : 0u);
    }
}
