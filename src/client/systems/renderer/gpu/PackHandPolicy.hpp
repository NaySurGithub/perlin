#pragma once
#include <cstddef>
#include <cstdint>

namespace perlin::gpu {
    inline bool PackBinaryAlpha(const uint8_t* pixels, int width, int height, size_t pitch) {
        if (!pixels || width <= 0 || height <= 0 || pitch < static_cast<size_t>(width) * 4)
            return false;
        for (int y = 0; y < height; ++y) {
            const uint8_t* row = pixels + static_cast<size_t>(y) * pitch;
            for (int x = 0; x < width; ++x) {
                const uint8_t a = row[static_cast<size_t>(x) * 4 + 3];
                if (a != 0 && a != 255) return false;
            }
        }
        return true;
    }
    // Vanilla blends hand meshes even for cutout skins. Iris requires these to
    // write G-buffers before deferred lighting, without alpha blending.
    inline bool PackOpaqueHand(bool binaryAlpha, uint8_t blend, bool premultiplied,
                               bool customBlend, bool depthWrite, bool solidSurface = false) {
        return (binaryAlpha || solidSurface) && blend == 1 && !premultiplied && !customBlend && depthWrite;
    }
}
