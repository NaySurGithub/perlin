#pragma once
#include <cstdint>

namespace perlin::bedrock {
    // Visit the circular search area in the same near-first, x-major ring order
    // as the old nested scan, without revisiting the interior of every ring.
    // Return false from visit to stop at a request budget.
    template<class Visit> void VisitChunkRings(int radius, Visit&& visit) {
        if (radius < 0) return;
        const auto square = [](int x) { return static_cast<int64_t>(x) * x; };
        const int64_t limit = square(radius);
        for (int ring = 0; ring <= radius; ++ring) {
            for (int dx = -ring; dx <= ring; ++dx) {
                const int step = (dx == -ring || dx == ring) ? 1 : 2 * ring;
                for (int dz = -ring; dz <= ring; dz += step) {
                    if (square(dx) + square(dz) <= limit && !visit(dx, dz)) return;
                }
            }
        }
    }
}
