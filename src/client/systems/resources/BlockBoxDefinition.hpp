#pragma once
#include "client/systems/resources/ServerBlocks.hpp"
#include "util/JsonValue.hpp"
namespace perlin {
    std::optional<BlockTransform> ParseBlockTransform(const json::Value* component);
    CollisionBox TransformBlockBox(const CollisionBox& box, const BlockTransform& transform);
    CollisionSet ParseBlockBoxComponent(const json::Value* component);
}
