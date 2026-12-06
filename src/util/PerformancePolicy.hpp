#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
namespace perlin::performance {
    template<class Clock, class Duration>
    constexpr typename Clock::time_point NextFrameDeadline(typename Clock::time_point previous,
        typename Clock::time_point frameStart, typename Clock::time_point now, Duration period) {
        const auto step = std::chrono::duration_cast<typename Clock::duration>(period);
        const auto next = previous + step;
        // Do not catch up with a burst after a missed deadline; reset the phase.
        if (next <= now || next < frameStart || next > now + step * 2)
            return std::max(now, frameStart + step);
        return next;
    }
    constexpr int AdaptiveDistance(int current, int maximum, double frameMs, int fpsCap,
                                   double elapsedMs) {
        if (maximum <= 8) return maximum;
        current = std::clamp(current, 8, maximum);
        const double target = 1000.0 / (fpsCap > 0 ? std::min(fpsCap, 60) : 60);
        if (frameMs > target * 1.25 && elapsedMs >= 1500.0)
            return std::max(8, current - 1);
        if (frameMs < target * 0.90 && elapsedMs >= 6000.0)
            return std::min(maximum, current + 1);
        return current;
    }
}
