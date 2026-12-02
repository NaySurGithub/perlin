#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    struct QuadRange { uint32_t quad = 0, quads = 0; };

    // The sort permutation maps destination indices to original indices.
    // Fixed points outside its moved interval never need copying or uploading.
    template<class Keys> QuadRange MovedQuadRange(const Keys& keys) noexcept {
        uint32_t first = 0, end = static_cast<uint32_t>(keys.size());
        while (first < end && keys[first].second == first) ++first;
        while (end > first && keys[end-1].second == end-1) --end;
        return {first, end-first};
    }

    // SortCache's ranges are in cache order. Clip to the current layer, then
    // combine small gaps; on very fragmented changes, bound command overhead
    // by using a single enclosing range. No bytes outside the layer are copied.
    inline void PlanTranslucentRanges(std::span<const QuadRange> dirty, uint32_t first,
                                      uint32_t count, std::vector<QuadRange>& out) {
        out.clear();
        if (!count) return;
        const uint64_t end = uint64_t{first} + count;
        for (const QuadRange& r : dirty) {
            const uint64_t lo = std::max<uint64_t>(first, r.quad);
            const uint64_t hi = std::min(end, uint64_t{r.quad} + r.quads);
            if (lo >= hi) continue;
            if (!out.empty() && lo <= uint64_t{out.back().quad} + out.back().quads + 4u) {
                auto& tail = out.back();
                tail.quads = static_cast<uint32_t>(std::max(hi, uint64_t{tail.quad} + tail.quads) - tail.quad);
            } else out.push_back({static_cast<uint32_t>(lo), static_cast<uint32_t>(hi-lo)});
        }
        if (out.size() > 8) {
            const auto last = out.back();
            out.front().quads = last.quad + last.quads - out.front().quad;
            out.resize(1);
        }
    }
}
