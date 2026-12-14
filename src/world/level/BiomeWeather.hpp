#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace perlin {
    struct BiomeWeather {
        float temperature = 0.8f;
        float downfall = 0.4f;
        bool precipitation = true;
        bool operator==(const BiomeWeather&) const = default;
    };
    using BiomeWeatherTable = std::array<std::optional<BiomeWeather>, 256>;

    inline bool ValidBiomeWeather(const BiomeWeather& climate) {
        return std::isfinite(climate.temperature) && std::isfinite(climate.downfall);
    }

    // A dry biome never precipitates. Java's altitude cooling is deliberately
    // separate from Bedrock's climate; the latter uses the server's values.
    inline int BiomeWeatherKind(BiomeWeather climate, int y, bool java) {
        if (!ValidBiomeWeather(climate) || !climate.precipitation)
            return 0;
        if (java && y > 80)
            climate.temperature -= (y - 80) * (0.05f / 40.0f);
        return climate.temperature < 0.15f ? 2 : 1;
    }
}
