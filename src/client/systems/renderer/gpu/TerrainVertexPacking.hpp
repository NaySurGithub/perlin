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
    inline bool NativeExactHalf(float value) noexcept {
        uint16_t h;
        return ExactHalf(value, h) && (!(h & 0x7fffu) || (h & 0x7c00u));
    }
    inline bool HalfUv(const Vertex& v) noexcept {
        return NativeExactHalf(v.u) && NativeExactHalf(v.v);
    }
    inline bool HalfPosition(const Vertex& v) noexcept {
        return NativeExactHalf(v.x) && NativeExactHalf(v.y) && NativeExactHalf(v.z);
    }
    // Only call after checking all positions and UVs in the mesh. Four
    // components use the widely supported RGBA16_FLOAT vertex format; the
    // shader's float3 input consumes the first three unchanged values.
    inline void PackHalfPositionUv(const Vertex& v, uint8_t* out) noexcept {
        uint16_t pos[4]{0,0,0,0x3c00u}, uv[2]{};
        ExactHalf(v.x,pos[0]); ExactHalf(v.y,pos[1]); ExactHalf(v.z,pos[2]);
        ExactHalf(v.u,uv[0]); ExactHalf(v.v,uv[1]);
        std::memcpy(out,pos,8);
        std::memcpy(out+8,&v.rgba,4);
        std::memcpy(out+12,uv,4);
        std::memcpy(out+16,&v.light,4);
    }
    inline void PackHalfUv(const Vertex& v, uint8_t* out) noexcept {
        uint16_t uv[2]{};
        ExactHalf(v.u,uv[0]); ExactHalf(v.v,uv[1]);
        std::memcpy(out,&v,16);
        std::memcpy(out+16,uv,4);
        std::memcpy(out+20,&v.light,4);
    }
}
