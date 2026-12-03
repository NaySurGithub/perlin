#pragma once
#include <algorithm>
#include <cstdint>
#include <cmath>

namespace perlin::weather_visuals {
    // Match Java's precipitation fade by squared horizontal distance, not a
    // hard radius cutoff. Corners of the square can be fully transparent.
    inline float Opacity(bool snow, float distanceSquared, int radius, float rain) {
        const float fade = 1.0f - distanceSquared / static_cast<float>(radius * radius);
        return std::clamp((0.5f + (snow ? 0.3f : 0.5f) * fade) * rain, 0.0f, 1.0f);
    }
    // Java int arithmetic wraps modulo 2^32, including negative world coordinates.
    inline uint32_t ColumnSeed(int x, int z) {
        const uint32_t a = static_cast<uint32_t>(x), b = static_cast<uint32_t>(z);
        return (a * a * 3121u + a * 45238971u) ^ (b * b * 418711u + b * 13761u);
    }
    inline float RainScroll(int64_t tick, float partial, int x, int z, float random) {
        const uint32_t a = static_cast<uint32_t>(x), b = static_cast<uint32_t>(z);
        const uint32_t phase = a * a * 3121u + a * 45238971u + b * b * 418711u + b * 13761u;
        return -(static_cast<float>((static_cast<uint32_t>(tick) + phase) & 31u) + partial) *
               (3.0f + random) / 32.0f;
    }
    // Rain density follows unmodified sky exposure, not time-of-day light or
    // block light. Covered caves should not inherit the surface rain fog.
    inline float RainFog(float rain, int skyLight, bool overworld) {
        return overworld ? std::clamp(rain, 0.0f, 1.0f) * std::clamp(skyLight, 0, 15) / 15.0f : 0.0f;
    }
}
