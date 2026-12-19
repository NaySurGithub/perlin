#pragma once
#include "client/systems/blocks/RayMaterials.hpp"
#include "util/Json.hpp"

namespace perlin::raymaterials {
    // Resolve names within the same pack directory as the texture set.
    template <class Load> Maps Decode(const std::string& contents, Load&& load) {
        Maps maps;
        const auto doc = json::Document::Parse(contents, true);
        if (!doc)
            return maps;
        const auto set = doc->root()["minecraft:texture_set"];
        const auto read = [&](json::View entry, Texture& dst, bool constant) {
            if (constant && entry.isArray() && entry.size() >= 3) {
                Pixel color{0, 0, 0, 255};
                for (size_t i = 0; i < 3; ++i) {
                    if (!entry[i].isNumber())
                        return;
                    color[i] = static_cast<uint8_t>(std::clamp(entry[i].integer(), 0, 255));
                }
                dst = {1, 1, {color.begin(), color.end()}};
                return;
            }
            const auto name = entry.str();
            if (name.empty() || name.find_first_of("/\\:") != std::string::npos ||
                name.find('\0') != std::string::npos || name == "." || name == "..")
                return;
            Texture image;
            const bool ext = name.ends_with(".png") || name.ends_with(".tga");
            if (!(ext ? load(name, image) : load(name + ".png", image) || load(name + ".tga", image)))
                return;
            if (image.width > 0 && image.height >= image.width && image.height % image.width == 0 &&
                image.pixels.size() / 4 >= static_cast<size_t>(image.width) * image.height)
                dst = std::move(image);
        };
        read(set["metalness_emissive_roughness"], maps.mer, true);
        read(set["normal"], maps.normal, true);
        if (maps.normal.pixels.empty())
            read(set["heightmap"], maps.height, false);
        return maps;
    }

}
