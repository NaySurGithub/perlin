#include "client/systems/multiplayer/PackStackOrder.hpp"
#include "client/systems/renderer/WeatherClimate.hpp"
#include "client/systems/renderer/gpu/PackAttachmentRouting.hpp"
#include "client/systems/javashaders/ShaderUsage.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace perlin;
int main() {
    int checks = 0, failures = 0;
    const auto check = [&](bool pass, const char* what) {
        ++checks;
        if (!pass) { ++failures; std::fprintf(stderr, "FAIL: %s\n", what); }
    };
    struct Offer { std::string uuid, version, label; };
    struct Entry { std::string uuid, version; };
    const std::vector<Offer> offers{{"winter", "1.0.0", "blue"}, {"hub", "1.0.0", "yellow"},
                                    {"winter", "2.0.0", "other"}, {"unused", "1.0.0", "unused"}};
    const std::vector<Entry> stack{{"winter", "1.0.0"}, {"HUB", "1.0.0"}};
    int missing = 0;
    auto miss = [&](const Entry&) { ++missing; };
    auto ordered = packstack::Order(offers, stack, miss);
    check(ordered.size() == 2 && ordered.front().label == "yellow" && ordered.back().label == "blue", "stack order overrides offer order");
    check(missing == 0, "both exact versions matched");
    ordered = packstack::Order(offers, std::vector<Entry>{{"winter", "3.0.0"}}, miss);
    check(ordered.empty() && missing == 1, "never silently substitute wrong revision");
    ordered = packstack::Order(offers, std::vector<Entry>{}, miss);
    check(ordered.empty(), "empty stack excludes unselected downloads");
    ordered = packstack::Order(offers, std::vector<Entry>{{"winter", "1.0.0"}, {"hub", "1.0.0"}, {"winter", "1.0.0"}}, miss);
    check(ordered.size() == 2 && ordered.back().label == "blue", "first duplicate occurrence wins");

    ChunkCodec::BiomeCells cells{};
    size_t used = 0;
    const uint8_t repeat = 0xff;
    check(!ChunkCodec::ParseBiomeStorage(&repeat, 1, used, cells, false) && used == 0, "reject first-section repeat");
    const uint8_t cold[] = {1, 24}; // numeric palette biome 12 (ice plains)
    check(ChunkCodec::ParseBiomeStorage(cold, sizeof(cold), used, cells, false) && used == sizeof(cold), "uniform cold section");
    check(std::ranges::all_of(cells, [](uint8_t id){return id == 12;}), "uniform biome expanded");
    for (int section = 1; section < 24; ++section) {
        check(ChunkCodec::ParseBiomeStorage(&repeat, 1, used, cells, true) && used == 1, "reuse preceding biome storage");
        check(std::ranges::all_of(cells, [](uint8_t id){return id == 12;}), "cold climate survives all repeated sections");
    }
    std::mt19937 rng(8913);
    for (int trial = 0; trial < 128; ++trial) {
        ChunkCodec::CellIds ids;
        for (auto& id : ids) id = static_cast<int>(rng() % (1 + trial));
        std::vector<uint8_t> encoded;
        ChunkCodec::WriteStorage(encoded, ids);
        check(ChunkCodec::ParseBiomeStorage(encoded.data(), encoded.size(), used, cells, false) && used == encoded.size(), "mixed biome section decodes");
        check(std::equal(ids.begin(), ids.end(), cells.begin()), "mixed biome values preserved");
        const auto before = cells;
        check(ChunkCodec::ParseBiomeStorage(&repeat, 1, used, cells, true) && cells == before, "mixed storage repeats losslessly");
        check(!ChunkCodec::ParseBiomeStorage(encoded.data(), encoded.size()-1, used, cells, true) && !used && cells == before, "truncated storage preserves prior section");
    }
    const auto coldServer = ResolveWeatherClimateByName(BiomeWeather{-0.3f, 0.5f, true}, nullptr, "minecraft:plains", false);
    check(BiomeWeatherKind(coldServer, 64, false) == 2, "server climate overrides warm local biome");
    check(BiomeWeatherKind({0.15f, 0.5f, true}, 64, false) == 1, "temperature threshold");
    check(BiomeWeatherKind({-0.5f, 0.5f, false}, 64, false) == 0, "dry biome has no precipitation");
    check(BiomeWeatherKind({0.3f, 0.5f, true}, 240, true) == 2 && BiomeWeatherKind({0.3f, 0.5f, true}, 240, false) == 1, "Java-specific altitude approximation");
    check(!ValidBiomeWeather({std::numeric_limits<float>::quiet_NaN(), 0.5f, true}), "invalid climate rejected");
    check(BiomeWeatherKind(ResolveWeatherClimateByName({}, nullptr, "minecraft:ice_plains", false), 64, false) == 2, "vanilla Bedrock alias fallback");
    check(BiomeWeatherKind(ResolveWeatherClimateByName({}, nullptr, "minecraft:cold_taiga", false), 64, false) == 2, "cold taiga fallback");
    check(BiomeWeatherKind(ResolveWeatherClimateByName({}, nullptr, "minecraft:desert", false), 64, false) == 0, "dry biome fallback");

    std::vector<unsigned> routed;
    const std::array<unsigned, 4> targets{10, 20, 0, 10};
    const auto resolve = [&](int index){return targets[index];};
    const auto route = [&](std::vector<int> indices){return gpu::ResolvePackAttachments(indices, targets.size(), 4, resolve, routed);};
    check(route({1}) && routed == std::vector<unsigned>{20}, "sparse shadow target 1 stays target 1");
    check(route({1,0}) && routed == std::vector<unsigned>{20,10}, "preserve reversed MRT routing");
    check(!route({0,3}) && routed.empty(), "reject duplicate physical attachment");
    check(!route({2}) && routed.empty(), "reject missing allocation");
    check(!route({-1}) && routed.empty(), "reject invalid index");
    check(!route({4}) && routed.empty(), "reject out of range index");
    check(route({}) && routed.empty(), "depth-only pass legal");
    check(!route({0,1,2,3,0}), "reject excessive MRT count");
    check(jshader::FragmentOutputCount("void main(){gl_FragDepth=1.;}") == 0, "depth-only source needs no color target");
    check(jshader::FragmentOutputCount("void main(){gl_FragData[1]=vec4(1.);}") == 2, "legacy fragment output count");
    check(jshader::FragmentOutputCount("layout(location=1) out vec4 color; void main(){color=vec4(1.);}") == 2, "explicit modern fragment location");
    check(jshader::FragmentOutputCount("out vec4 a; out vec4 b; void f(out vec4 c){}") == 2, "implicit outputs exclude helper arguments");
    check(jshader::FragmentOutputCount("// gl_FragData[15]\nvoid main(){}") == 0, "comments do not allocate unused targets");
    std::printf("winter rendering: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
