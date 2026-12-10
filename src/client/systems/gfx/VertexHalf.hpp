#pragma once

#include <bit>
#include <cstdint>

namespace perlin::mesh {
    // Exclude subnormal halves: some vertex fetch implementations flush them.
    inline bool ExactNormalHalf(float value) noexcept {
        const uint32_t mag = std::bit_cast<uint32_t>(value) & 0x7fffffffu;
        return mag == 0 || (mag - 0x38800000u <= 0x477fe000u - 0x38800000u && !(mag & 0x1fffu));
    }
}
