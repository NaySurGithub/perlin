#pragma once
namespace perlin::uwp {
    constexpr bool WantsRelative(bool requested, bool active, bool text, bool touch) {
        return requested && active && !text && !touch;
    }
    constexpr bool LogicalCaptured(bool wanted, bool actual, bool controller, bool touch, bool active) {
        return active && (touch || (wanted && (actual || controller)));
    }
    constexpr float PixelCoordinate(float value, int logical, int pixels) {
        return logical > 0 && pixels > 0 ? value * static_cast<float>(pixels) / static_cast<float>(logical) : value;
    }
    constexpr float PointerSpeed(float seconds, int framebufferHeight) {
        return 980.0f * seconds * static_cast<float>(framebufferHeight > 0 ? framebufferHeight : 720) / 720.0f;
    }
}
