#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::emotes {
    enum class Id : uint8_t { None, Wave };

    struct Clip {
        Id id;
        std::string_view key;
        std::string_view packetId;
        std::string_view name;
        uint32_t ticks;
    };

    // Save slots by stable key, independent of display names and catalog order.
    inline constexpr Clip kWave{Id::Wave, "wave", "63695168-0bda-5316-9e71-eb64a405dd7d", "Wave", 36};
    inline constexpr std::array kCatalog{kWave};
    using Slots = std::array<Id, 8>;

    inline const Clip* Find(Id id) {
        for (const auto& clip : kCatalog)
            if (clip.id == id)
                return &clip;
        return nullptr;
    }

    inline Slots LoadSlots(const std::vector<std::string>& keys) {
        Slots slots{};
        for (std::size_t i = 0; i < std::min(slots.size(), keys.size()); ++i) {
            for (const auto& clip : kCatalog)
                if (keys[i] == clip.key && std::ranges::find(slots, clip.id) == slots.end())
                    slots[i] = clip.id;
        }
        return slots;
    }

    inline std::vector<std::string> SaveSlots(const Slots& slots) {
        std::vector<std::string> keys(slots.size());
        for (std::size_t i = 0; i < slots.size(); ++i)
            if (const auto* clip = Find(slots[i]))
                keys[i] = clip->key;
        return keys;
    }
}
