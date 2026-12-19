#pragma once
#include <algorithm>
#include <cmath>

namespace perlin::rayvolume {
    class AdaptiveQuality {
    public:
        void Reset() {
            *this = AdaptiveQuality{};
        }
        int Select(float setting, double gpuMs) {
            if (!std::isfinite(setting) || setting < 2.5f) {
                Reset();
                return std::isfinite(setting) ? static_cast<int>(std::round(std::clamp(setting, 0.0f, 2.0f)))
                                              : 0;
            }
            if (!std::isfinite(gpuMs) || gpuMs <= 0.0 || gpuMs > 1000.0)
                return level;
            if (promotionDelay)
                --promotionDelay;
            average = samples == 0 ? gpuMs : average + (gpuMs - average) * 0.125;
            ++samples;
            if (gpuMs > 18.0)
                ++slowFrames;
            consecutiveSlow = gpuMs > 21.0 ? consecutiveSlow + 1 : 0;
            // Back off quickly on sustained overload. Give the new setting
            // a full window to settle before making a second change.
            if (level > 0 && ((consecutiveSlow >= 6 && !settling) ||
                              (samples >= 45 && (average > 18.0 || slowFrames >= 10)))) {
                --level;
                promotionDelay = 135;
                settling = true;
                samples = slowFrames = consecutiveSlow = 0;
            } else if (samples >= 45) {
                if (!promotionDelay && slowFrames < 2 && level < 2 && average < (level == 0 ? 10.0 : 7.0))
                    ++level;
                samples = slowFrames = consecutiveSlow = 0;
                settling = false;
            }
            return level;
        }

    private:
        int level = 0, samples = 0;
        int consecutiveSlow = 0, slowFrames = 0, promotionDelay = 0;
        bool settling = false;
        double average = 0.0;
    };
}
