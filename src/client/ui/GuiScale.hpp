#pragma once

#include <algorithm>

namespace perlin::ui {
    constexpr int ScaledGuiExtent(int pixels, int scale) {
        const int divisor = std::max(1, scale);
        return pixels > 0 ? pixels / divisor + (pixels % divisor != 0) : 0;
    }

    struct PaperDollPlacement {
        float centerX, feetY, pixelsPerBlock;
    };

    // Anchor the feet in framebuffer space. Changing pose or arm span must
    // never reposition the HUD preview. Inventory models use their own layout.
    inline PaperDollPlacement PlacePaperDoll(int guiW, int guiH, int guiScale, float option) {
        constexpr float inset = 22.5f;
        const float scale = static_cast<float>(std::max(guiScale, 1));
        const float requested = 14.85f * std::clamp(option, .5f, 2.5f);
        const float block = std::min({requested, std::max(1.f, (guiW - 4.f - inset / scale) / 1.2f),
                                      std::max(1.f, (guiH - 4.f - inset / scale) / 2.05f)}) *
                            scale;
        const float origin = 3.f * scale + inset;
        return {origin + block * .55f, origin + block * 2.05f, block};
    }

    inline int JavaGuiScale(int framebufferW, int framebufferH, int option) {
        int scale = 1;
        while ((option <= 0 || scale != option) && framebufferW / (scale + 1) >= 320 &&
               framebufferH / (scale + 1) >= 240)
            scale++;
        return std::max(1, scale);
    }
}
