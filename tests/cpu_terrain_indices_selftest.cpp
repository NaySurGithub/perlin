#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include <array>
#include <cstdio>
#include <random>

using namespace perlin::gpu;

int main() {
    if (CanUseLocalCpuRun(1, 6) || CanUseLocalCpuRun(0, 0) || CanUseLocalCpuRun(0, 7) ||
        CanUseLocalCpuRun(0, kLocalIndexCount + 6) || CanUseLocalCpuRun(UINT32_MAX - 3, 12))
        return 1;
    if (!CanUseLocalCpuRun(0, kLocalIndexCount) || !BatchCpuTerrainRuns(4, true, true, 4) ||
        BatchCpuTerrainRuns(3, true, true, 4) || BatchCpuTerrainRuns(4, true, true, 3) ||
        BatchCpuTerrainRuns(5, false, false, 10) || !BatchCpuTerrainRuns(2, true, false, 2))
        return 2;
    std::mt19937 rng(74);
    constexpr std::array<uint32_t, 6> pattern{0, 1, 2, 0, 2, 3};
    for (unsigned i = 0; i < 100000; ++i) {
        const uint32_t first = (rng() % (INT32_MAX / 4 - kLocalQuadCount)) * 6;
        const uint32_t count = 6 * (1 + rng() % kLocalQuadCount);
        if (!CanUseLocalCpuRun(first, count))
            return 3;
        const uint32_t base = LocalVertexBase(first);
        for (uint32_t k : {0u, count - 1, static_cast<uint32_t>(rng() % count)}) {
            const uint32_t local = k / 6 * 4 + pattern[k % 6];
            const uint32_t global = (first + k) / 6 * 4 + pattern[(first + k) % 6];
            if (local >= UINT16_MAX || base + local != global || base > INT32_MAX)
                return 4;
        }
    }
    std::puts("100000 CPU terrain index ranges preserve the original global indices and order");
}
