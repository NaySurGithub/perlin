#pragma once
#include "util/JsonValue.hpp"

#include <cstdint>
#include <map>
#include <vector>

namespace perlin {
    struct NetworkNbtTags {
        uint8_t type = 0;
        std::map<std::string, NetworkNbtTags, std::less<>> fields;
        std::vector<NetworkNbtTags> items;

        uint8_t FieldType(std::string_view name) const {
            const auto field = fields.find(name);
            return field == fields.end() ? 0 : field->second.type;
        }
    };

    bool NetworkNbtToJson(const std::vector<uint8_t>& bytes, json::Value& out);
    bool NetworkNbtToJson(const std::vector<uint8_t>& bytes, json::Value& out, NetworkNbtTags* tags);
    size_t NetworkNbtPrefix(const uint8_t* data, size_t size, json::Value& out);
}
