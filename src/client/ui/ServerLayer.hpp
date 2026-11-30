#pragma once
#include "client/ui/Scene.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace perlin::ui {
    struct ServerLayerData {
        struct Bar {
            std::string title;
            float progress = 1.0f;
            int color = 0;
            int overlay = 0;
        };
        std::vector<Bar> bars;
        bool scoreboard = false;
        std::string scoreboardTitle;
        std::vector<std::pair<std::string, int>> rows;
        std::string toastTitle, toastMessage;
        bool toast = false;
        bool Empty() const { return bars.empty() && !scoreboard && !toast; }
    };

    inline constexpr float kToastEnterSeconds = 0.5f;
    inline constexpr float kToastExitSeconds = 0.4f;
    inline constexpr int kToastOpacitySteps = 16;

    inline int ToastOpacityStep(float elapsed, float displaySeconds) {
        const float in = elapsed / kToastEnterSeconds;
        const float out = (displaySeconds + kToastExitSeconds - elapsed) / kToastExitSeconds;
        return static_cast<int>(std::clamp(std::min(in, out), 0.0f, 1.0f) * kToastOpacitySteps + 0.5f);
    }

    SceneDoc BuildToastLayer(const std::string& title, const std::string& message, int guiW, int opacityStep);
    SceneDoc BuildServerLayer(const ServerLayerData& data, int guiW, int guiH);
    std::string ServerLayerSignature(const ServerLayerData& data, int guiW, int guiH);
}
