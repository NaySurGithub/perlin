#include "client/systems/resources/BlockBoxDefinition.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin;
static void Check(bool v, const char* why) {
    if (!v) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}
static CollisionSet Parse(const char* text) {
    json::Value json;
    std::string error;
    Check(json::Value::Parse(text, json, error), "bad fixture");
    return ParseBlockBoxComponent(&json);
}
int main() {
    const auto pad =
        Parse(R"({"enabled":1,"boxes":[{"minX":1,"minY":0,"minZ":1,"maxX":15,"maxY":1,"maxZ":15}]})");
    Check(pad.defined && pad.boxes.size() == 1, "network lily pad shape missing");
    Check(pad.boxes[0] == CollisionBox{0.0625f, 0, 0.0625f, 0.9375f, 0.0625f, 0.9375f},
          "network corners treated as origin/size");
    const auto authored = Parse(R"({"origin":[-7,0,-7],"size":[14,1,14]})");
    Check(authored.boxes == pad.boxes, "pack and network encodings disagree");
    const auto dropper = Parse(
        R"({"boxes":[{"minX":0,"minY":0,"minZ":0,"maxX":16,"maxY":4,"maxZ":16},{"minX":4,"minY":4,"minZ":4,"maxX":12,"maxY":12,"maxZ":12}]})");
    Check(dropper.boxes.size() == 2 && dropper.boxes[1][4] == 0.75f,
          "multi-box item dropper collapsed to a cube");
    const auto disabled = Parse(R"({"enabled":0,"boxes":[{"origin":[-8,0,-8],"size":[16,16,16]}]})");
    Check(disabled.defined && disabled.boxes.empty(), "disabled component still has a box");
    Check(Parse(R"({"boxes":[{"minX":0,"maxX":16}]})").boxes.empty(),
          "malformed network box became full cube");
    Check(Parse(R"({"origin":[-8,0,-8],"size":[16,0,16]})").boxes.empty(), "zero-height box has collision");
    Check(Parse(R"({"boxes":[{"minY":0,"maxY":16}]})").boxes.empty(), "partial corners became full cube");
    Check(Parse(R"({"origin":[1e100,0,0]})").boxes.empty(), "unrepresentable origin admitted");
    Check(Parse(R"({"origin":[3e38,0,0],"size":[3e38,16,16]})").boxes.empty(), "overflowing box admitted");
    Check(Parse(R"({"boxes":false})").boxes.empty(), "malformed box collection became full cube");
    Check(!ParseBlockBoxComponent(nullptr).defined, "missing component overrides vanilla");
    const auto lattice = Parse(R"({"origin":[-8,0,-8],"size":[16,10,2]})");
    const auto latticeCollision =
        Parse(R"({"boxes":[{"minX":0,"minY":0,"minZ":0,"maxX":16,"maxY":10,"maxZ":2}]})");
    Check(lattice.boxes.size() == 1 && latticeCollision.boxes == lattice.boxes,
          "lattice collision and selection encodings disagree");
    constexpr CollisionBox expected[] = {
        {0, 0, 0, 1, 0.625f, 0.125f},
        {0, 0, 0, 0.125f, 0.625f, 1},
        {0, 0, 0.875f, 1, 0.625f, 1},
        {0.875f, 0, 0, 1, 0.625f, 1},
    };
    for (int turns = 0; turns < 4; ++turns) {
        json::Value wire;
        std::string error;
        Check(json::Value::Parse("{\"RY\":" + std::to_string(turns) + "}", wire, error),
              "bad rotation fixture");
        const auto transform = ParseBlockTransform(&wire);
        Check(transform && TransformBlockBox(lattice.boxes.front(), *transform) == expected[turns],
              "network rotation left the lattice on the wrong side");
    }
    json::Value authoredTransform;
    std::string error;
    Check(json::Value::Parse(R"({"rotation":[0,90,0],"scale":[1,1,0.5],"translation":[1,0,0]})",
                             authoredTransform, error),
          "bad authored transformation fixture");
    const auto transform = ParseBlockTransform(&authoredTransform);
    Check(transform && TransformBlockBox(lattice.boxes.front(), *transform) ==
                           CollisionBox{0.3125f, 0, 0, 0.375f, 0.625f, 1},
          "authored box did not scale, rotate and translate with the model");
    std::cout << "custom block boxes passed\n";
}
