#pragma once

#include <chrono>

namespace perlin::gpu {
    // Retry a failed initial surface without changing the configured renderer.
    // Once a normal frame is submitted, regular surface recovery takes over.
    class StartupFrameRecovery {
    public:
        using Clock = std::chrono::steady_clock;
        enum class Action { None, FirstMiss, Recreate, Report };

        Action Observe(bool submitted, bool drawable, Clock::time_point now) {
            if (complete)
                return Action::None;
            if (submitted) {
                complete = true;
                return Action::None;
            }
            if (!drawable) {
                waiting = false;
                return Action::None;
            }
            if (!waiting) {
                waiting = true;
                since = now;
                return retries == 0 ? Action::FirstMiss : Action::None;
            }
            const auto delay = std::chrono::seconds(retries == 0 ? 2 : 6);
            if (now - since < delay || retries >= 3)
                return Action::None;
            since = now;
            return ++retries <= 2 ? Action::Recreate : Action::Report;
        }

        bool Complete() const { return complete; }

    private:
        bool complete = false, waiting = false;
        unsigned retries = 0;
        Clock::time_point since{};
    };
}
