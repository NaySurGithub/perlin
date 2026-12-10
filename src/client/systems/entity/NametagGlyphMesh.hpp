#pragma once
#include <cstdint>
#include <vector>

namespace perlin::entity {
    // Shadow primitives must precede foreground primitives for alpha blending.
    // Both reference the same glyph vertex buffer and use identical draw state.
    inline void FinishNametagGlyphs(std::vector<uint32_t>& shadowIndices,
                                    const std::vector<uint32_t>& textIndices) {
        shadowIndices.insert(shadowIndices.end(), textIndices.begin(), textIndices.end());
    }
}
