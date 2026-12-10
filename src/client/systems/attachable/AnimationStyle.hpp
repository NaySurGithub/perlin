#pragma once

#include <atomic>

namespace perlin::anim {
    inline std::atomic<int> gFirstPersonStyle{0};
    inline std::atomic<int> gThirdPersonStyle{0};

    constexpr bool DefaultClassic(bool javaEdition, bool bedrockAnimations) {
        return javaEdition || !bedrockAnimations;
    }

    inline bool Classic(const std::atomic<int>& style, bool javaEdition, bool bedrockAnimations) {
        const int s = style.load(std::memory_order_relaxed);
        return s == 1 ? true : s == 2 ? false : DefaultClassic(javaEdition, bedrockAnimations);
    }

    inline bool ClassicFirstPerson(bool javaEdition, bool bedrockAnimations) {
        return Classic(gFirstPersonStyle, javaEdition, bedrockAnimations);
    }

    inline bool ClassicThirdPerson(bool javaEdition, bool bedrockAnimations) {
        return Classic(gThirdPersonStyle, javaEdition, bedrockAnimations);
    }
}
