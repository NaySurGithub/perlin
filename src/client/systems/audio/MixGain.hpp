#pragma once
#include <algorithm>
#include <cmath>

namespace perlin::audio {
    // Six decibels of headroom for the game mix. Never raise quiet sounds or alter
    // pack-authored volume ratios; only limit peaks when many sounds overlap.
    inline constexpr float kMixHeadroom = 0.5f;
    inline float VoiceGain(float volume, float categoryGain) {
        return std::clamp(volume, 0.0f, 1.0f) * std::clamp(categoryGain, 0.0f, 1.0f);
    }
    inline void NormalizeStereo(float& left, float& right) {
        left *= kMixHeadroom;
        right *= kMixHeadroom;
        const float peak = std::max(std::fabs(left), std::fabs(right));
        if (peak > 0.8f) {
            // Stereo-linked soft limiting keeps the direction of overlapping sounds.
            const float gain = (0.8f + 0.2f * std::tanh((peak - 0.8f) / 0.2f)) / peak;
            left *= gain;
            right *= gain;
        }
    }
}
