#pragma once
#include <cstdint>
#include "client/features/singleplayer/BdsWorldSettings.hpp"
#include <string>

namespace perlin::ui {
    enum class WorldSoftware : uint8_t { Bds, Perlite };
}

namespace perlin::screen {
    // What starting a singleplayer world needs: an existing world by folder, or a new one with the settings the
    // Create New World screen chose.
    struct WorldLaunch {
        std::string folder;
        std::string name;
        bool fresh = false;
        std::string seedText;
        int gameMode = 0;
        int difficulty = 2;
        bool cheats = false;
        bool flat = false;
        bool structures = true;
        bool bonusChest = false;
        bool hardcore = false;
        ui::WorldSoftware software = ui::WorldSoftware::Bds;
        bool bdsConsent = false; // user chose Create/Play with the visible BDS terms notice
        bds::Values bdsProperties, bdsRules, bdsExperiments;
        std::string flatLayers; // "minecraft:bedrock*1,minecraft:dirt*2,..." bottom up, for a superflat world
    };

}
