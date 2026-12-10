#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/blocks/JavaFoliage.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <set>
#include <string_view>

static void Check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}
// Independent expression of the Java chunk tracking bytecode (non-prefetch path).
static bool Reference(int dx, int dz, int radius) {
    const auto a = std::max(0, std::abs(dx) - 1), b = std::max(0, std::abs(dz) - 1);
    const auto minOffset = std::min(a, b), maxOffset = std::max(a, b);
    return minOffset * minOffset + maxOffset * maxOffset < radius * radius;
}
int main() {
    using namespace perlin;
    using K = FoliageTintKind;
    for (int r = 2; r <= 128; ++r) {
        int count = 0;
        for (int dz = -r - 2; dz <= r + 2; ++dz)
            for (int dx = -r - 2; dx <= r + 2; ++dx) {
                const bool ref = Reference(dx, dz, r),
                           actual = InJavaViewDistance(-137, 219, -137 + dx, 219 + dz, r);
                Check(ref == actual, "Java footprint mismatch");
                Check(!actual || InJavaViewDistance(-137, 219, -137 + dx, 219 + dz, r, 2),
                      "prefetch misses visible chunk");
                count += actual;
            }
        if (r == 6 || r == 8 || r == 12 || r == 16 || r == 32)
            std::cout << "radius " << r << ": " << count << " eligible chunk columns\n";
    }
    Check(EffectiveViewDistance(32, 6) == 6 && EffectiveViewDistance(4, 8) == 4 &&
              EffectiveViewDistance(16, 0) == 16,
          "server/local distance cap");
    Check(EffectiveViewDistance(0, 0) == 2 && EffectiveViewDistance(999, 0) == 128, "distance bounds");
    Check(!InJavaViewDistance(std::numeric_limits<int>::min(), 0, std::numeric_limits<int>::max(), 0, 128),
          "overflow on world bounds");
    Check(!InJavaViewDistance(0, 0, 0, 0, 0), "zero radius");
    Check(JavaFoliageKind("minecraft:spruce_leaves") == K::Evergreen, "spruce registration");
    Check(JavaFoliageKind("minecraft:birch_leaves") == K::Birch, "birch registration");
    for (auto name : {"minecraft:oak_leaves", "minecraft:acacia_leaves", "minecraft:jungle_leaves",
                      "minecraft:dark_oak_leaves", "minecraft:mangrove_leaves", "minecraft:vine"})
        Check(JavaFoliageKind(name) == K::Biome, "biome foliage registration");
    for (auto name :
         {"minecraft:cherry_leaves", "minecraft:azalea_leaves", "minecraft:azalea_leaves_flowered",
          "minecraft:pale_oak_leaves", "minecraft:cave_vines", "minecraft:twisting_vines"})
        Check(JavaFoliageKind(name) == K::Untinted, "untinted foliage registration");
    Check(JavaFoliageKind("custom:oak_leaves") == K::Other &&
              JavaFoliageKind("minecraft:leaf_litter") == K::Dry,
          "custom or dry registration");
    Check(JavaFoliageFallback(K::Evergreen, "swamp") == TintRgb(0x619961), "spruce tint");
    Check(JavaFoliageFallback(K::Birch, "plains") == TintRgb(0x80a755), "birch tint");
    Check(JavaFoliageFallback(K::Biome, "minecraft:plains") == TintRgb(0x77ab2f), "plains tint");
    Check(JavaFoliageFallback(K::Biome, "minecraft:swampland") == TintRgb(0x6a7039), "swamp tint alias");
    Check(JavaFoliageFallback(K::Biome, "minecraft:mangrove_swamp") == TintRgb(0x8db127), "mangrove tint");
    Check(JavaFoliageFallback(K::Biome, "pale_garden") == TintRgb(0x878d76), "pale garden tint");
    Check(JavaFoliageFallback(K::Dry, "plains") == TintRgb(0xa37546), "dry foliage tint");
    Check(JavaFoliageFallback(K::Untinted, "plains") == TintRgb(0xffffff), "untinted white");
    Check(JavaFoliageFallback(K::Biome, "unknown:biome") == TintRgb(0x77ab2f), "not-ready fallback");
    std::set<std::string_view> names;
    for (const auto& e : kJavaFoliageBiomes) {
        Check(names.insert(e.biome).second, "duplicate biome");
        Check(JavaFoliageBiome(e.biome) == &e, "lookup roundtrip");
        Check(e.foliage <= 0xffffff && e.dry <= 0xffffff, "RGB range");
    }
    Check(names.size() == 67, "reference row count");
    std::cout
        << "Java view footprint (all 127 radii), server limits, foliage registrations, 67 biome records and fallback tests passed\n";
}
