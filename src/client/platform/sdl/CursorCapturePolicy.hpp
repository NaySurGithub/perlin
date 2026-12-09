#pragma once

namespace perlin::platform {
    constexpr bool RestoreAfterText(bool requested, bool focused, bool touch, bool freeCursor) {
        return requested && focused && !touch && !freeCursor;
    }
}
