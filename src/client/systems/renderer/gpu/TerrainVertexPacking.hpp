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
    inline bool HalfUv(const Vertex& v) noexcept {
        uint16_t a,b;
        if (!ExactHalf(v.u,a) || !ExactHalf(v.v,b)) return false;
        const auto safe = [](uint16_t h) { return !(h & 0x7fffu) || (h & 0x7c00u); };
        return safe(a) && safe(b);
    }
    inline void PackHalfUv(const Vertex& v, uint8_t* out) noexcept {
        uint16_t uv[2]{};
        ExactHalf(v.u,uv[0]); ExactHalf(v.v,uv[1]);
        std::memcpy(out,&v,16);
        std::memcpy(out+16,uv,4);
        std::memcpy(out+20,&v.light,4);
    }
}
