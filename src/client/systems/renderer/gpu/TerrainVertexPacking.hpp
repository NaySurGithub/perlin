#pragma once
#include "client/systems/gfx/Tessellator.hpp"
#include <bit>
#include <cstdint>
#include <cstring>

namespace perlin::gpu {
    // Exact conversion only. Never round a custom model's texture coordinates.
    inline bool ExactHalf(float value, uint16_t& out) noexcept {
        const uint32_t b = std::bit_cast<uint32_t>(value), mag=b & 0x7fffffffu;
        const uint32_t sign = (b>>16)&0x8000u;
        if (!mag) { out=static_cast<uint16_t>(sign); return true; }
        const int e=static_cast<int>((b>>23)&255u)-127;
        if (e < -24 || e > 15) return false;
        const uint32_t frac=b&0x7fffffu;
        if (e>=-14) {
            if (frac&0x1fffu) return false;
            out=static_cast<uint16_t>(sign | (static_cast<uint32_t>(e+15)<<10) | (frac>>13));
        } else {
            const uint32_t sig=frac|0x800000u;
            const int shift=-e-1;
            if (sig&((1u<<shift)-1u)) return false;
            out=static_cast<uint16_t>(sign | (sig>>shift));
        }
        return true;
    }
    // A normal binary16 (or signed zero) is exactly representable when
    // the float exponent lies in the half-normal range and its low 13
    // mantissa bits are zero. Subnormal halves are deliberately excluded
    // because some backends flush them on vertex fetch.
    inline bool ExactNormalHalf(float value) noexcept {
        const uint32_t mag = std::bit_cast<uint32_t>(value) & 0x7fffffffu;
        return mag == 0 || (mag - 0x38800000u <= 0x477fe000u - 0x38800000u && !(mag & 0x1fffu));
    }
    inline bool HalfUv(const Vertex& v) noexcept {
        return ExactNormalHalf(v.u) && ExactNormalHalf(v.v);
    }
    // Only call after every source UV has passed HalfUv. No second
    // representability check or subnormal conversion in the upload loop.
    inline uint16_t ValidatedNormalHalf(float value) noexcept {
        const uint32_t bits = std::bit_cast<uint32_t>(value);
        const uint32_t mag = bits & 0x7fffffffu;
        return static_cast<uint16_t>(((bits >> 16) & 0x8000u) | (mag ? (mag - 0x38000000u) >> 13 : 0u));
    }
    inline void PackValidatedHalfUv(const Vertex& v, uint8_t* out) noexcept {
        const uint16_t uv[2] = {ValidatedNormalHalf(v.u), ValidatedNormalHalf(v.v)};
        std::memcpy(out, &v, 16);
        std::memcpy(out + 16, uv, 4);
        std::memcpy(out + 20, &v.light, 4);
    }
    inline void PackHalfUv(const Vertex& v, uint8_t* out) noexcept {
        uint16_t uv[2]{};
        ExactHalf(v.u,uv[0]); ExactHalf(v.v,uv[1]);
        std::memcpy(out,&v,16);
        std::memcpy(out+16,uv,4);
        std::memcpy(out+20,&v.light,4);
    }
}
