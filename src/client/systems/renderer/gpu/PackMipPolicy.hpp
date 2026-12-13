#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <conduit/device.hpp>
namespace perlin::gpu {
    inline uint32_t PackMipCount(uint32_t w, uint32_t h, bool requested, conduit::format_use support) {
        if (!requested) return 1;
        return conduit::has(support, conduit::format_use::mip_blit) ? std::bit_width(std::max(w, h)) : 0;
    }
}
