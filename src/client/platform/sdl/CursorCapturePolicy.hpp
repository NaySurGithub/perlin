#pragma once

#include <algorithm>
#include <optional>
#include <utility>

namespace perlin::platform {
    struct CursorPosition {
        float x, y;
    };

    inline std::optional<CursorPosition> TakeCursorReturnPosition(std::optional<CursorPosition>& saved,
                                                                  bool focused, int width, int height) {
        const auto position = std::exchange(saved, std::nullopt);
        if (!position || !focused || width <= 0 || height <= 0)
            return std::nullopt;
        return CursorPosition{std::clamp(position->x, 0.0f, static_cast<float>(width - 1)),
                              std::clamp(position->y, 0.0f, static_cast<float>(height - 1))};
    }

    constexpr bool WantsNativeCapture(bool requested, bool focused, bool minimized, bool text, bool touch,
                                      bool freeCursor, bool focusPause) {
        return requested && focused && !minimized && !text && !touch && !freeCursor && !focusPause;
    }

    constexpr bool RestoreAfterText(bool requested, bool focused, bool touch, bool freeCursor) {
        return requested && focused && !touch && !freeCursor;
    }
}
