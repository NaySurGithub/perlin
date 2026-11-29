#pragma once

#include <cstdint>
#include <deque>
#include <optional>

namespace perlin {
    class ScreenTextureAnimations {
    public:
        struct Frame {
            uint32_t effect;
            float progress;
        };

        void Enqueue(uint32_t effect) {
            effects.push_back(effect);
            if (effects.size() == 1)
                ticksLeft = kDuration;
        }

        void Tick() {
            if (effects.empty() || --ticksLeft != 0)
                return;
            effects.pop_front();
            if (!effects.empty())
                ticksLeft = kDuration;
        }

        std::optional<Frame> Current() const {
            if (effects.empty())
                return std::nullopt;
            return Frame{effects.front(), static_cast<float>(kDuration - ticksLeft) / kDuration};
        }

    private:
        static constexpr int kDuration = 40;
        std::deque<uint32_t> effects;
        int ticksLeft = 0;
    };
}
