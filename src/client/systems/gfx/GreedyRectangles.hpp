#pragma once
#include <array>
#include <bit>
#include <cstdint>

namespace perlin::mesh {
    struct Rectangle {
        uint16_t cell;
        uint8_t width, height;
    };
    struct RectanglePlan {
        std::array<Rectangle, 256> rectangles{};
        unsigned count = 0;
    };
    // Each cell has a unique face. The predicate checks material and exact
    // affine shading continuity from the anchor. Never merge across a gap.
    template <class Matches>
    RectanglePlan GreedyRectangles(std::array<uint16_t, 16> rows, Matches matches, bool improve = true) {
        const auto build = [&](std::array<uint16_t, 16> remaining, bool transpose) {
            const auto original = [](int i) { return (i % 16) * 16 + i / 16; };
            const auto match = [&](int a, int b, int dx, int dy) {
                return transpose ? matches(original(a), original(b), dy, dx) : matches(a, b, dx, dy);
            };
            RectanglePlan plan;
            for (int y = 0; y < 16; ++y)
                while (remaining[y]) {
                    const int x = std::countr_zero(static_cast<unsigned>(remaining[y]));
                    const int cell = y * 16 + x;
                    int w = 1, h = 1;
                    while (x + w < 16 && (remaining[y] & (1u << (x + w))) && match(cell, cell + w, w, 0))
                        ++w;
                    const auto mask = static_cast<uint16_t>(((1u << w) - 1u) << x);
                    for (int dy = 1; y + dy < 16; ++dy) {
                        if ((remaining[y + dy] & mask) != mask)
                            break;
                        int dx = 0;
                        while (dx < w && match(cell, cell + dy * 16 + dx, dx, dy))
                            ++dx;
                        if (dx < w)
                            break;
                        h = dy + 1;
                    }
                    for (int dy = 0; dy < h; ++dy)
                        remaining[y + dy] &= static_cast<uint16_t>(~mask);
                    plan.rectangles[plan.count++] = {static_cast<uint16_t>(transpose ? original(cell) : cell),
                                                     static_cast<uint8_t>(transpose ? h : w),
                                                     static_cast<uint8_t>(transpose ? w : h)};
                }
            return plan;
        };
        auto base = build(rows, false);
        if (!improve || base.count < 2)
            return base;
        // Height-first scan can avoid splitting T-junctions that the
        // width-first scan encounters in a different order.
        std::array<uint16_t, 16> columns{};
        for (unsigned y = 0; y < 16; ++y) {
            unsigned row = rows[y];
            while (row) {
                const unsigned x = std::countr_zero(row);
                columns[x] |= static_cast<uint16_t>(1u << y);
                row &= row - 1;
            }
        }
        auto better = build(columns, true);
        if (better.count < base.count)
            base = better;
        return base;
    }
}
