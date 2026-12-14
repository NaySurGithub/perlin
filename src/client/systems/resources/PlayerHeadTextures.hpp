#pragma once
#include "client/systems/resources/TextureLoader.hpp"
#include <cstdint>
#include <string>
#include <string_view>

namespace perlin::playerheads {
    // The path is the validated /texture/<hash> from the profile property.
    // Requests never block rendering; missing/pending textures use the default head.
    bool Get(const std::string& path, Texture& out);
    bool Available(const std::string& path);
    uint64_t Revision();
    bool Normalize(Texture& texture);

    inline std::string FromItemKey(std::string_view key) {
        constexpr std::string_view marker = "!head=";
        const size_t at = key.find(marker);
        return at == std::string_view::npos ? std::string{} : std::string(key.substr(at + marker.size()));
    }
}
