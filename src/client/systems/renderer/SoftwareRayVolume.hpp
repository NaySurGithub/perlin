#pragma once

#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace perlin::rayvolume {
    inline constexpr int kSide = 64;
    inline constexpr int kTextureSize = 512;
    inline constexpr size_t kCells = size_t{kSide} * kSide * kSide;
    inline constexpr size_t kMaterials = 65536;
    inline constexpr size_t kMaterialTexels = 3;
    inline constexpr size_t kLightStart = kCells + kMaterials * kMaterialTexels;
    inline constexpr size_t kLights = 16 * 16 * 16;
    inline constexpr size_t kPixels = kLightStart + kLights;
    inline constexpr int kTextureHeight = static_cast<int>(kPixels / kTextureSize);
    inline constexpr size_t kBytes = kPixels * 4;
    static_assert(kPixels % kTextureSize == 0);
    constexpr size_t MaterialIndex(uint16_t id) { return kCells + size_t{id} * kMaterialTexels; }
    static_assert(kTextureSize * kTextureSize == kCells);

    // EmptyBrick is emitted only after checking all 64 cells of a 4^3 region.
    // 1 remains reserved for the CPU material-cache sentinel.
    enum class CellKind : uint8_t {
        Empty = 0,
        EmptyBrick = 16,
        Transmissive = 32,
        Unknown = 127,
        LowerSlab = 160,
        UpperSlab = 192,
        Steps = 208,
        Foliage = 224,
        Solid = 255
    };
    inline constexpr int kBrick = 4;
    using Cell = std::array<uint8_t, 4>;
    constexpr size_t Index(int x, int y, int z) {
        return static_cast<size_t>(x) + kSide * (static_cast<size_t>(z) + kSide * static_cast<size_t>(y));
    }
    constexpr Cell Encode(CellKind kind, unsigned tile = 0, unsigned emission = 0) {
        return {static_cast<uint8_t>(tile & 255u), static_cast<uint8_t>((tile >> 8u) & 255u),
                static_cast<uint8_t>(emission > 15 ? 15 : emission), static_cast<uint8_t>(kind)};
    }
    // One deterministic area-light candidate per 4x4x4 brick. Keep the candidates
    // separate from the filtered table so partial column refreshes never feed back.
    using LightGrid = std::array<Cell, kLights>;
    constexpr size_t LightIndex(int x, int y, int z) {
        return static_cast<size_t>(x + 16 * (z + 16 * y));
    }
    inline void ConsiderLight(LightGrid& sources, int x, int y, int z, Cell cell) {
        if (!cell[2] || cell[3] != static_cast<uint8_t>(CellKind::Solid))
            return;
        Cell& best = sources[LightIndex(x / 4, y / 4, z / 4)];
        if (cell[2] > best[3])
            best = {static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(z), cell[2]};
    }
    inline void BuildLightGrid(const LightGrid& sources, Cell* output) {
        std::fill_n(output, kLights, Cell{});
        std::array<int, kLights> scores{};
        for (const Cell& light : sources) {
            if (!light[3])
                continue;
            const int lx = light[0] / 4, ly = light[1] / 4, lz = light[2] / 4;
            for (int y = std::max(0, ly - 2); y <= std::min(15, ly + 2); ++y)
                for (int z = std::max(0, lz - 2); z <= std::min(15, lz + 2); ++z)
                    for (int x = std::max(0, lx - 2); x <= std::min(15, lx + 2); ++x) {
                        const int dx = 8 * x + 3 - 2 * light[0], dy = 8 * y + 3 - 2 * light[1],
                                  dz = 8 * z + 3 - 2 * light[2];
                        const int score = 16 * light[3] * light[3] / (4 + dx * dx + dy * dy + dz * dz);
                        const auto i = LightIndex(x, y, z);
                        if (score > scores[i]) {
                            scores[i] = score;
                            output[i] = light;
                        }
                    }
        }
    }

    // Columns are 16 blocks wide and aligned to the brick lattice. The
    // caller overwrites all cells of each dirty column before marking it.
    inline size_t MarkEmptyBricks(Cell* pixels, int x0, int z0) {
        size_t empty = 0;
        for (int y = 0; y < kSide; y += kBrick)
            for (int z = z0; z < z0 + 16; z += kBrick)
                for (int x = x0; x < x0 + 16; x += kBrick) {
                    bool clear = true;
                    for (int dy = 0; dy < kBrick && clear; ++dy)
                        for (int dz = 0; dz < kBrick; ++dz) {
                            const auto* row = pixels + Index(x, y + dy, z + dz);
                            if (row[0][3] | row[1][3] | row[2][3] | row[3][3]) {
                                clear = false;
                                break;
                            }
                        }
                    if (!clear) continue;
                    ++empty;
                    for (int dy = 0; dy < kBrick; ++dy)
                        for (int dz = 0; dz < kBrick; ++dz)
                            for (int dx = 0; dx < kBrick; ++dx)
                                pixels[Index(x+dx,y+dy,z+dz)][3] = static_cast<uint8_t>(CellKind::EmptyBrick);
                }
        return empty;
    }
    constexpr bool Inside(int x, int y, int z) {
        return x >= 0 && x < kSide && y >= 0 && y < kSide && z >= 0 && z < kSide;
    }
}
