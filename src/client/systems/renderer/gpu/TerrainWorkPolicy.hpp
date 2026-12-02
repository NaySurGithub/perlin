#pragma once
#include <cstdint>
#include <algorithm>
#include <span>

namespace perlin::gpu {
    inline constexpr uint32_t kOptNearFirst = 16u;

    // Eight lanes cooperate on each chunk. Large, well-populated or sparse
    // record sets amortize the group barrier and chunk-table upload; small
    // worlds keep the original flat dispatch. 65535 is a portable 1D limit.
    inline constexpr uint32_t kChunksPerCullGroup = 8;
    inline constexpr uint32_t ChunkCullGroups(uint32_t chunks) noexcept {
        return chunks / kChunksPerCullGroup + (chunks % kChunksPerCullGroup != 0);
    }
    inline constexpr bool GroupedCullWorthwhile(uint32_t slots, uint32_t live, uint32_t chunks) noexcept {
        if (slots < 2048 || !chunks || !live || ChunkCullGroups(chunks) > 65535) return false;
        return uint64_t{live} >= uint64_t{chunks} * 6 ||
               (slots >= 4096 && uint64_t{live} * 4 <= uint64_t{slots} * 3 &&
                uint64_t{live} >= uint64_t{chunks} * 2);
    }

    struct ShadowRowRange { uint32_t first = 0, end = 0; };
    template<class Row>
    inline ShadowRowRange TerrainShadowRows(std::span<const Row> rows, uint32_t first, uint32_t end) noexcept {
        if (rows.empty() || first >= end) return {};
        const auto begin = std::partition_point(rows.begin(), rows.end(), [first](const Row& row) {
            return uint64_t{row.start} + row.count <= first;
        });
        const auto finish = std::partition_point(begin, rows.end(), [end](const Row& row) {
            return row.start < end;
        });
        return {static_cast<uint32_t>(begin - rows.begin()), static_cast<uint32_t>(finish - rows.begin())};
    }

    // The pyramid touches roughly one third as many texels as the depth target.
    // Require enough candidate triangles to amortize it on a bandwidth-limited GPU.
    // This is a heuristic, not a measured hardware speedup. Hysteresis avoids
    // oscillating when a few chunks stream in or out near the threshold.
    inline bool TerrainOcclusionWorthwhile(bool unified, bool active, uint64_t candidateIndices,
                                           uint32_t width, uint32_t height) noexcept {
        if (width < 8 || height < 8 || !candidateIndices) return false;
        if (!unified) return true;
        const uint64_t pixels = uint64_t{width} * height;
        const uint64_t threshold = std::max<uint64_t>(240000, pixels / 3);
        return candidateIndices >= (active ? threshold * 3 / 4 : threshold);
    }
}
