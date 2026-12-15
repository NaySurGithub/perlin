#pragma once

#include "client/systems/model/EmoteCatalog.hpp"
#include "util/SimClock.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <glm/vec3.hpp>
#include <numbers>

namespace perlin::emotes {
    struct Playback {
        using Time = SimClock::clock::time_point;
        Id id = Id::None;
        Time started{};

        float Seconds(Time now) const {
            return std::chrono::duration<float>(now - started).count();
        }

        bool Active(Time now) const {
            return id == Id::Wave && now >= started && Seconds(now) < kWave.ticks / 20.f;
        }

        bool Start(Id next, Time now) {
            if (next != Id::Wave || Active(now))
                return false;
            id = next;
            started = now;
            return true;
        }
    };

    struct Pose {
        float weight = 0;
        float armRoll = 0;
        float headRoll = 0;

        void Blend(glm::vec3& arm, glm::vec3& head, float unitsPerDegree = 1.f) const {
            const glm::vec3 target = glm::vec3(-12.f, 0.f, armRoll) * unitsPerDegree;
            arm += (target - arm) * weight;
            head.z += headRoll * unitsPerDegree * weight;
        }
    };

    // Model-space degrees. Ease up from the current pose, sweep twice and lower the arm.
    inline Pose Sample(const Playback& playback, Playback::Time now) {
        if (!playback.Active(now))
            return {};
        const float t = playback.Seconds(now);
        constexpr float lift = .32f;
        constexpr float duration = kWave.ticks / 20.f;
        const float edge = std::clamp(std::min(t, duration - t) / lift, 0.f, 1.f);
        const float weight = edge * edge * (3.f - 2.f * edge);
        const float phase = std::clamp((t - lift) / (duration - 2.f * lift), 0.f, 1.f);
        const float sweep = std::cos(4.f * std::numbers::pi_v<float> * phase);
        return {weight, 137.f - 17.f * sweep, -7.f + 2.f * sweep};
    }
}
