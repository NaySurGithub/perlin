#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace perlin::rayvolume {
    inline constexpr int kSide = 64;
    inline constexpr int kTextureSize = 512;
    inline constexpr size_t kCells = size_t{kSide} * kSide * kSide;
    inline constexpr size_t kMaterials = 65536;
    inline constexpr size_t kMaterialTexels = 3;
    inline constexpr size_t kPixels = kCells + kMaterials * kMaterialTexels;
    inline constexpr int kTextureHeight = static_cast<int>(kPixels / kTextureSize);
    inline constexpr size_t kBytes = kPixels * 4;
    static_assert(kPixels % kTextureSize == 0);
    constexpr size_t MaterialIndex(uint16_t id) { return kCells + size_t{id} * kMaterialTexels; }
    static_assert(kTextureSize * kTextureSize == kCells);

    // EmptyBrick is emitted only after checking all 64 cells of a 4^3 region.
    // 1 remains reserved for the CPU material-cache sentinel.
    enum class CellKind : uint8_t { Empty = 0, EmptyBrick = 16, Transmissive = 32, Unknown = 127,
                                    LowerSlab = 160, UpperSlab = 192, Solid = 255 };
    inline constexpr int kBrick = 4;
    using Cell = std::array<uint8_t, 4>;
    constexpr size_t Index(int x, int y, int z) {
        return static_cast<size_t>(x) + kSide * (static_cast<size_t>(z) + kSide * static_cast<size_t>(y));
    }
    constexpr Cell Encode(CellKind kind, unsigned tile = 0, unsigned emission = 0) {
        return {static_cast<uint8_t>(tile & 255u), static_cast<uint8_t>((tile >> 8u) & 255u),
                static_cast<uint8_t>(emission > 15 ? 15 : emission), static_cast<uint8_t>(kind)};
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
                        for (int dz = 0; dz < kBrick && clear; ++dz)
                            for (int dx = 0; dx < kBrick && clear; ++dx)
                                clear = pixels[Index(x+dx,y+dy,z+dz)][3] == 0;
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
