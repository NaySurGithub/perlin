#pragma once
#include "util/Env.hpp"

#include <atomic>

namespace perlin::anim {
    inline std::atomic<int> gFirstPersonStyle{0};
    inline std::atomic<int> gThirdPersonStyle{0};

    inline bool DefaultClassic(bool javaEdition) {
        static const bool modern = PERLIN_ENV("PERLIN_MODERN_ANIMATIONS") != nullptr;
        return javaEdition && !modern;
    }

    inline bool Classic(const std::atomic<int>& style, bool javaEdition) {
        const int s = style.load(std::memory_order_relaxed);
        return s == 1 ? true : s == 2 ? false : DefaultClassic(javaEdition);
    }

    inline bool ClassicFirstPerson(bool javaEdition) {
        return Classic(gFirstPersonStyle, javaEdition);
    }

    inline bool ClassicThirdPerson(bool javaEdition) {
        return Classic(gThirdPersonStyle, javaEdition);
    }
}
