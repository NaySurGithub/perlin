#pragma once

#include "client/systems/resources/TextureLoader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::raymaterials {
    // Keep a compact map only for tiles with authored data. Each entry is a
    // pair of 16x16 images. The first eight rows are the tile indirection table.
    inline constexpr int kSide = 16, kWidth = 1024, kTiles = 8192, kHeader = kTiles / kWidth;
    inline constexpr int kPerRow = kWidth / kSide;
    using Pixel = std::array<uint8_t, 4>;

    struct Maps {
        Texture mer, normal, height;
        bool Empty() const {
            return mer.pixels.empty() && normal.pixels.empty() && height.pixels.empty();
        }
    };

    class Atlas {
    public:
        void Add(int tile, const Maps& maps) {
            if (tile < 0 || tile >= kTiles || maps.Empty() || count >= kTiles)
                return;
            const int column = count % kPerRow, row = count / kPerRow;
            if (!column)
                pixels.resize(static_cast<size_t>(kWidth) * (kHeader + (row + 1) * kSide * 2));
            ++count;
            const bool mer = !maps.mer.pixels.empty(), normal = !maps.normal.pixels.empty();
            const bool bump = normal || !maps.height.pixels.empty();
            auto& index = pixels[tile];
            index = {static_cast<uint8_t>(column), static_cast<uint8_t>(row),
                     static_cast<uint8_t>(mer | (bump << 1)), 0};
            const auto sample = [](const Texture& image, int x, int y) {
                const auto s = static_cast<size_t>(image.width);
                const auto coord = [s](int v) {
                    return ((v + kSide) % kSide * 2 + 1) * s / (2 * kSide);
                };
                return image.pixels.data() + 4 * (coord(x) + coord(y) * s);
            };
            for (int y = 0; y < kSide; ++y)
                for (int x = 0; x < kSide; ++x) {
                    const auto i = (kHeader + row * kSide * 2 + y) * kWidth + column * kSide + x;
                    if (mer) {
                        std::copy_n(sample(maps.mer, x, y), 4, pixels[i].begin());
                        index[3] = std::max(index[3], pixels[i][1]);
                    }
                    auto& n = pixels[i + kSide * kWidth];
                    if (normal)
                        std::copy_n(sample(maps.normal, x, y), 4, n.begin());
                    else if (bump) {
                        const auto h = [&](int a, int b) {
                            return float(sample(maps.height, a, b)[0]);
                        };
                        const float dx = (h(x - 1, y) - h(x + 1, y)) / 255.0f;
                        const float dy = (h(x, y + 1) - h(x, y - 1)) / 255.0f;
                        const float scale = 127.0f / std::sqrt(1.0f + dx * dx + dy * dy);
                        n = {static_cast<uint8_t>(128 + dx * scale), static_cast<uint8_t>(128 + dy * scale),
                             static_cast<uint8_t>(128 + scale), 255};
                    }
                }
        }
        unsigned Emission(int tile) const {
            return pixels.empty() || tile < 0 || tile >= kTiles ? 0u : (pixels[tile][3] + 16u) / 17u;
        }
        std::span<const uint8_t> Bytes() const {
            return {reinterpret_cast<const uint8_t*>(pixels.data()), pixels.size() * sizeof(Pixel)};
        }
        int Count() const {
            return count;
        }

    private:
        std::vector<Pixel> pixels;
        int count = 0;
    };
}
