#include "client/systems/renderer/SoftwareRayVolume.hpp"
#include "client/systems/renderer/SoftwareRayQuality.hpp"
#include "client/systems/resources/BundledShaderPack.hpp"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace perlin::rayvolume;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (false)
int main(int argc, char**) {
    // Every world-space cell must map to exactly one RGBA8 pixel.
    std::vector<bool> used(kCells, false);
    for (int y = 0; y < kSide; ++y)
        for (int z = 0; z < kSide; ++z)
            for (int x = 0; x < kSide; ++x) {
                const auto index = Index(x, y, z);
                CHECK(index < kCells && !used[index]);
                CHECK((index / kTextureSize) * kTextureSize + index % kTextureSize == index);
                used[index] = true;
            }
    for (unsigned tile = 0; tile < 8192; ++tile)
        for (unsigned light = 0; light < 16; ++light) {
            const auto c = Encode(CellKind::Solid, tile, light);
            CHECK(unsigned(c[0]) + unsigned(c[1]) * 256u == tile && c[2] == light && c[3] == 255);
        }
    CHECK(Encode(CellKind::Unknown)[3] == 127 && Encode(CellKind::Empty)[3] == 0);
    CHECK(!Inside(-1, 0, 0) && !Inside(64, 0, 0) && Inside(63, 63, 63));
    CHECK(perlin::IsBundledName("Vibrant Visuals") && perlin::IsPathTracingName("Path-Tracing (RTX)"));
    CHECK(!perlin::IsPathTracingName("RTXPathTracing_2"));
    CHECK(std::strstr(perlin::BundledPathTracingMeta(), "\"softwareRayTracing\": true"));
    std::vector<Cell> grid(kCells, Encode(CellKind::Empty));
    grid[Index(2, 2, 2)] = Encode(CellKind::Unknown);
    grid[Index(6, 2, 2)] = Encode(CellKind::LowerSlab);
    CHECK(MarkEmptyBricks(grid.data(), 0, 0) == 254);
    CHECK(grid[Index(3, 3, 3)][3] == 0 && grid[Index(7, 3, 3)][3] == 0);
    CHECK(grid[Index(8, 0, 0)][3] == 16 && grid[Index(16, 0, 0)][3] == 0);
    AdaptiveQuality quality;
    for (int i = 0; i < 44; ++i) CHECK(quality.Select(3, 5) == 0);
    CHECK(quality.Select(3, 5) == 1);
    for (int i = 0; i < 44; ++i) CHECK(quality.Select(3, 5) == 1);
    CHECK(quality.Select(3, 5) == 2);
    for (int i = 0; i < 45; ++i) quality.Select(3, 25);
    CHECK(quality.Select(3, 25) == 1);
    CHECK(quality.Select(0, 5) == 0 && quality.Select(3, 0) == 0);
    if (argc > 1) std::puts(perlin::BundledPathTracingMeta());
    else std::puts("software ray volume selftest passed");
}
