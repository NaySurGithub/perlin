#include "client/systems/blocks/RayTextureSet.hpp"

#include <cstdio>

using namespace perlin::raymaterials;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                             \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

int main() {
    int loads = 0;
    const auto load = [&](const std::string& name, perlin::Texture& out) {
        ++loads;
        if (name == "stone mer.tga") {
            out = {1, 1, {45, 128, 32, 255}};
            return true;
        }
        if (name == "relief.png") {
            out = {16, 16, std::vector<uint8_t>(16 * 16 * 4)};
            out.pixels[4] = 255;
            return true;
        }
        if (name == "bad.png") {
            out = {16, 16, {255}};
            return true;
        }
        return false;
    };
    Atlas atlas;
    CHECK(atlas.Bytes().empty() && !atlas.Emission(0));
    CHECK(Decode("bad", load).Empty());
    CHECK(Decode(R"({"minecraft:texture_set":{"normal":"../bad","heightmap":"C:\\bad"}})", load).Empty());
    CHECK(loads == 0);
    CHECK(Decode(R"({"minecraft:texture_set":{"normal":"bad.png"}})", load).Empty());
    auto maps = Decode(R"({"minecraft:texture_set":{
        "metalness_emissive_roughness":"stone mer", "heightmap":"relief.png"}})",
                       load);
    CHECK(loads == 4);
    atlas.Add(8191, maps);
    CHECK(atlas.Count() == 1 && atlas.Emission(8191) == 8 && atlas.Emission(8192) == 0);
    const auto bytes = atlas.Bytes();
    CHECK(bytes.size() == kWidth * (kHeader + 32) * 4);
    CHECK(bytes[8191 * 4 + 2] == 3 && bytes[8191 * 4 + 3] == 128);
    CHECK(bytes[kHeader * kWidth * 4] == 45 && bytes[kHeader * kWidth * 4 + 2] == 32);
    CHECK(bytes[(kHeader + 16) * kWidth * 4] < 128 && bytes[(kHeader + 16) * kWidth * 4 + 1] == 128);
    maps = Decode(R"({"minecraft:texture_set":{
        "metalness_emissive_roughness":[255,255,0],"normal":[128,128,255],"heightmap":"ignored"}})",
                  load);
    CHECK(loads == 4 && maps.normal.width == 1 && maps.height.pixels.empty());
    for (int i = 0; i < 64; ++i)
        atlas.Add(i, maps);
    CHECK(atlas.Bytes()[63 * 4] == 0 && atlas.Bytes()[63 * 4 + 1] == 1);
    CHECK(atlas.Bytes()[(kHeader + 32) * kWidth * 4] == 255 && atlas.Emission(63) == 15);
    CHECK(atlas.Bytes()[64 * 4 + 2] == 0 && atlas.Emission(64) == 0);
    std::puts("ray material tests passed");
}
