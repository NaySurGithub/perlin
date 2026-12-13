#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace perlin::gpu {
    // Leave 0xffff unused (also safe for backends with strip-cut state).
    inline constexpr uint32_t kLocalQuadCount = 16383;
    inline constexpr uint32_t kLocalIndexCount = kLocalQuadCount * 6;
    inline constexpr uint32_t kOptLocalIndices = 8u;
    constexpr uint32_t LocalRunCount(uint32_t count) noexcept {
        return count / kLocalIndexCount + (count % kLocalIndexCount != 0);
    }
    constexpr uint32_t LocalVertexBase(uint32_t first) noexcept {
        return first / 6 * 4;
    }
    constexpr uint32_t LocalRunLength(uint32_t count) noexcept {
        return std::min(count, kLocalIndexCount);
    }
    constexpr bool CanUseLocalCpuRun(uint32_t first, uint32_t count) noexcept {
        return first % 6 == 0 && count != 0 && count % 6 == 0 && count <= kLocalIndexCount &&
               uint64_t{first} + count <= uint64_t{UINT32_MAX} + 1 && LocalVertexBase(first) <= INT32_MAX;
    }
    // CPU-written arguments for a handful of draws cost more work than native direct calls on DX12.
    constexpr bool BatchCpuTerrainRuns(size_t count, bool multi, bool dx12, uint32_t limit) noexcept {
        return multi && count >= (dx12 ? 4u : 2u) && count <= limit;
    }
    // Upper bound for any partition of total indices into at most runs nonempty ranges.
    constexpr uint32_t LocalRunBound(uint32_t total, uint32_t runs) noexcept {
        return total && runs ? runs + (total - 1) / kLocalIndexCount : 0;
    }
}
