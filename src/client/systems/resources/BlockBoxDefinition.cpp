#include "client/systems/resources/BlockBoxDefinition.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace perlin {
    namespace {
        bool Enabled(const json::Value& value) {
            if (value.IsBool())
                return value.BoolOr();
            if (value.IsNumber())
                return std::isfinite(value.NumberOr()) && value.NumberOr() != 0;
            return true;
        }
        bool Box(const json::Value& value, CollisionBox& out) {
            if (!value.IsObject())
                return false;
            if (const auto* enabled = value.Find("enabled"); enabled && !Enabled(*enabled))
                return false;
            constexpr const char* keys[] = {"minX", "minY", "minZ", "maxX", "maxY", "maxZ"};
            bool corners = false;
            for (const char* key : keys)
                corners |= value.Find(key) != nullptr;
            if (corners) {
                for (int i = 0; i < 6; ++i) {
                    const auto* coordinate = value.Find(keys[i]);
                    if (!coordinate || !coordinate->IsNumber() || !std::isfinite(coordinate->NumberOr()))
                        return false;
                    out[i] = std::clamp(static_cast<float>(coordinate->NumberOr() / 16.0), 0.0f, 1.0f);
                }
            } else {
                float origin[] = {-8, 0, -8}, size[] = {16, 16, 16};
                const auto triple = [&](const char* key, float* result) {
                    const auto* array = value.Find(key);
                    if (!array)
                        return true;
                    if (!array->IsArray() || array->ArrayOrEmpty().size() != 3)
                        return false;
                    for (int i = 0; i < 3; ++i) {
                        if (!array->ArrayOrEmpty()[i].IsNumber() || !std::isfinite(array->ArrayOrEmpty()[i].NumberOr()) ||
                            std::abs(array->ArrayOrEmpty()[i].NumberOr()) > std::numeric_limits<float>::max())
                            return false;
                        result[i] = static_cast<float>(array->ArrayOrEmpty()[i].NumberOr());
                    }
                    return true;
                };
                if (!triple("origin", origin) || !triple("size", size))
                    return false;
                for (int i = 0; i < 3; ++i) {
                    const float offset = i == 1 ? 0 : 8;
                    out[i] = (origin[i] + offset) / 16;
                    out[i + 3] = (origin[i] + offset + size[i]) / 16;
                }
            }
            for (float coordinate : out)
                if (!std::isfinite(coordinate))
                    return false;
            return out[3] > out[0] && out[4] > out[1] && out[5] > out[2];
        }
    }
    std::optional<BlockTransform> ParseBlockTransform(const json::Value* component) {
        if (!component || !component->IsObject())
            return std::nullopt;
        BlockTransform transform;
        const auto* rotation = component->Find("rotation");
        const auto* translation = component->Find("translation");
        const auto* scale = component->Find("scale");
        const auto array = [](const json::Value* value) {
            return value && value->IsArray();
        };
        const auto read = [](const json::Value* value, float& target, float multiplier = 1.0f) {
            if (value && value->IsNumber() && std::isfinite(value->NumberOr()) &&
                std::abs(value->NumberOr()) <= std::numeric_limits<float>::max() / multiplier)
                target = static_cast<float>(value->NumberOr()) * multiplier;
        };
        if (array(rotation) || array(translation) || array(scale)) {
            const auto vector = [&](const json::Value* value, float (&out)[3]) {
                if (array(value))
                    for (size_t i = 0; i < std::min<size_t>(3, value->ArrayOrEmpty().size()); ++i)
                        read(&value->ArrayOrEmpty()[i], out[i]);
            };
            vector(rotation, transform.rotation);
            vector(translation, transform.translation);
            vector(scale, transform.scale);
        } else {
            constexpr const char* rotationKeys[] = {"RX", "RY", "RZ"};
            constexpr const char* translationKeys[] = {"TX", "TY", "TZ"};
            constexpr const char* scaleKeys[] = {"SX", "SY", "SZ"};
            for (size_t i = 0; i < 3; ++i) {
                read(component->Find(rotationKeys[i]), transform.rotation[i], 90);
                read(component->Find(translationKeys[i]), transform.translation[i]);
                read(component->Find(scaleKeys[i]), transform.scale[i]);
            }
        }
        return transform;
    }

    CollisionBox TransformBlockBox(const CollisionBox& box, const BlockTransform& transform) {
        auto rotation = block_transform::TransformRotation(transform.rotation);
        // Quarter turns should keep touching faces on exact block boundaries.
        if (std::all_of(std::begin(transform.rotation), std::end(transform.rotation), [](float axis) {
                return std::fmod(axis, 90.0f) == 0;
            }))
            for (auto& row : rotation)
                for (float& axis : row)
                    axis = std::round(axis);
        const float infinity = std::numeric_limits<float>::infinity();
        CollisionBox bounds{infinity, infinity, infinity, -infinity, -infinity, -infinity};
        for (unsigned corner = 0; corner < 8; ++corner) {
            float point[3];
            for (unsigned axis = 0; axis < 3; ++axis)
                point[axis] = box[axis + ((corner & (1u << axis)) ? 3 : 0)];
            block_transform::Place(rotation, transform.translation, transform.scale, point);
            for (unsigned axis = 0; axis < 3; ++axis) {
                bounds[axis] = std::min(bounds[axis], point[axis]);
                bounds[axis + 3] = std::max(bounds[axis + 3], point[axis]);
            }
        }
        return bounds;
    }

    CollisionSet ParseBlockBoxComponent(const json::Value* component) {
        CollisionSet result;
        if (!component)
            return result;
        result.defined = true;
        if (!Enabled(*component))
            return result;
        if (component->IsBool() || component->IsNumber()) {
            result.boxes.push_back({0, 0, 0, 1, 1, 1});
            return result;
        }
        if (const auto* enabled = component->Find("enabled"); enabled && !Enabled(*enabled))
            return result;
        const auto add = [&](const json::Value& value) {
            CollisionBox box;
            if (Box(value, box))
                result.boxes.push_back(box);
        };
        if (component->IsArray()) {
            for (const auto& value : component->ArrayOrEmpty())
                add(value);
        } else if (const auto* boxes = component->Find("boxes")) {
            if (!boxes->IsArray())
                return result;
            for (const auto& value : boxes->ArrayOrEmpty())
                add(value);
        } else
            add(*component);
        return result;
    }
}
