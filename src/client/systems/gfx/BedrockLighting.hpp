#pragma once

#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/renderer/Environment.hpp"

namespace perlin {
    struct BedrockLightingInputs {
        Dimension dimension = Dimension::Overworld;
        double worldTicks = 6000.0;
        uint64_t simulationTick = 0;
        float rain = 0.0f;
        float thunder = 0.0f;
        float brightness = 0.5f;
        float nightVision = 0.0f;
        float darkness = 0.0f;
        float partialTick = 0.0f;
        bool lightningFlash = false;
    };

    class BedrockDarknessFade {
    public:
        void Tick(int remainingTicks);
        float At(float partialTick) const;

    private:
        int elapsed = 0;
        bool target = false;
        float start = 0.0f;
        float previous = 0.0f;
        float current = 0.0f;
    };

    float BedrockNightVision(int remainingTicks);
    void BuildBedrockLightmap(const BedrockLightingInputs& inputs, uint8_t out[kLightmapBytes]);
}
