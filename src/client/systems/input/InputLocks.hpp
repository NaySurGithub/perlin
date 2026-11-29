#pragma once

#include <cstdint>

namespace perlin::inputlock {
    inline constexpr uint32_t Camera = 1u << 1;
    inline constexpr uint32_t Movement = 1u << 2;
    inline constexpr uint32_t Lateral = 1u << 4;
    inline constexpr uint32_t Sneak = 1u << 5;
    inline constexpr uint32_t Jump = 1u << 6;
    inline constexpr uint32_t Mount = 1u << 7;
    inline constexpr uint32_t Dismount = 1u << 8;
    inline constexpr uint32_t Forward = 1u << 9;
    inline constexpr uint32_t Backward = 1u << 10;
    inline constexpr uint32_t Left = 1u << 11;
    inline constexpr uint32_t Right = 1u << 12;

    constexpr uint32_t FromServer(uint32_t locks) {
        // The client retains a 16-bit permission mask and owns bit 3 locally.
        constexpr uint32_t serverBits = 0xffffu & ~(1u << 3);
        if (locks & Movement)
            locks |= Lateral | Sneak | Jump | Mount | Dismount;
        return locks & serverBits;
    }
}
