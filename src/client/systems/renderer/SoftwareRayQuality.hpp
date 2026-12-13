#pragma once
#include <algorithm>
#include <cmath>

namespace perlin::rayvolume {
    class AdaptiveQuality {
    public:
        void Reset() { level = 0; samples = 0; average = 0.0; }
        int Select(float setting, double gpuMs) {
            if (!std::isfinite(setting) || setting < 2.5f) {
                Reset();
                return std::isfinite(setting) ? static_cast<int>(std::round(std::clamp(setting, 0.0f, 2.0f))) : 0;
            }
            if (!std::isfinite(gpuMs) || gpuMs <= 0.0 || gpuMs > 1000.0) return level;
            average = samples == 0 ? gpuMs : average + (gpuMs - average) * 0.125;
            ++samples;
            // At most one step per observation window. More headroom is
            // needed to enable a second bounce than to increase ray reach.
            if (samples >= 45) {
                if (average > 18.0 && level > 0) --level;
                else if (level == 0 && average < 10.0) ++level;
                else if (level == 1 && average < 7.0) ++level;
                samples = 0;
            }
            return level;
        }
    private:
        int level = 0, samples = 0;
        double average = 0.0;
    };
}
