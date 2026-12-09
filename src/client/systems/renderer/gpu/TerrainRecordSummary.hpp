#pragma once
#include <cstdint>
#include <span>

namespace perlin::gpu {
    // Bit zero remains the LOD flag. A nonzero upper 24-bit count certifies
    // the seven-bit occupied-face mask, so large/legacy records can fall back.
    constexpr uint32_t TerrainRecordFlags(bool lod, std::span<const uint32_t, 7> faces) noexcept {
        uint64_t total = 0;
        uint32_t mask = 0;
        for (uint32_t i = 0; i < faces.size(); ++i) {
            total += faces[i];
            if (faces[i]) mask |= 1u << i;
        }
        return uint32_t(lod) | (total <= 0xffffffu ? (uint32_t(total) << 8) | (mask << 1) : 0u);
    }
    constexpr uint32_t TerrainRecordTotal(uint32_t flags) noexcept { return flags >> 8; }
    constexpr uint32_t TerrainRecordMask(uint32_t flags) noexcept { return (flags >> 1) & 0x7fu; }
}
