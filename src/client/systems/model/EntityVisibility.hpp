#pragma once
#include <cmath>
#include <cstdint>

namespace perlin::entity {
    inline bool HiddenByMetadata(uint64_t flags, float scale) {
        constexpr uint64_t invisible = 1ull << 5;
        return (flags & invisible) != 0 || !std::isfinite(scale) || scale <= 0.0f;
    }
    inline bool NameAllowedByMetadata(uint64_t flags, float scale, bool flagsKnown) {
        constexpr uint64_t nameMask = (1ull << 14) | (1ull << 15);
        return !HiddenByMetadata(flags, scale) && (!flagsKnown || (flags & nameMask) != 0);
    }
}
