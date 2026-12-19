#pragma once
#include "world/level/Level.hpp"
#include "world/level/lighting/ChunkLighting.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#include <chrono>
#include <cstdint>
#include <unordered_map>

namespace perlin {
    class LightBandCache {
    public:
        using TimePoint = std::chrono::steady_clock::time_point;

        explicit LightBandCache(const LightRegistry& registry) : registry(registry) {}

        uint8_t At(Level& level, int bx, int by, int bz, TimePoint now);

        // While a chunk mesher keeps the level's light store current (it relights changed chunks on
        // its workers), a refresh of a cached band uses columns that are lit but out of date as they
        // are instead of relighting them on the calling (render) thread. A band still out of date after
        // kMaxDeferred is relit here anyway. New bands are always lit in full.
        void SetDeferRelight(bool defer) {
            deferRelight = defer;
        }

    private:
        struct Band {
            ChunkLighting::Result lit;
            TimePoint at;
            uint64_t counter = 0;
            uint64_t area = 0;
            TimePoint staleSince{}; // first refresh that used out-of-date columns as they were
        };
        static constexpr std::chrono::milliseconds kMaxDeferred{1000};

        const LightRegistry& registry;
        std::unordered_map<uint64_t, Band> bands;
        const Level* owner = nullptr;
        TimePoint budgetFrame{};
        int budget = 0;
        uint64_t lightGeneration = 0;
        bool deferRelight = false;
    };
}
