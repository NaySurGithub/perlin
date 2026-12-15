#pragma once

#include <array>
#include <string_view>

namespace perlin::bedrock {
    struct SpearTiming {
        std::string_view item;
        int swingTicks;
        int raiseTicks;
        int dismountTicks;
        int knockbackTicks;
        int damageTicks;
    };

    inline constexpr std::array kSpearTimings{
        SpearTiming{"minecraft:wooden_spear", 13, 15, 100, 200, 300},
        SpearTiming{"minecraft:stone_spear", 15, 14, 90, 180, 275},
        SpearTiming{"minecraft:copper_spear", 17, 13, 80, 165, 250},
        SpearTiming{"minecraft:iron_spear", 19, 12, 50, 135, 225},
        SpearTiming{"minecraft:golden_spear", 19, 14, 70, 170, 275},
        SpearTiming{"minecraft:diamond_spear", 21, 10, 60, 130, 200},
        SpearTiming{"minecraft:netherite_spear", 23, 8, 50, 110, 175},
    };

    constexpr const SpearTiming* FindSpear(std::string_view item) {
        if (!item.ends_with("_spear"))
            return nullptr;
        for (const auto& spear : kSpearTimings)
            if (spear.item == item)
                return &spear;
        return nullptr;
    }

    constexpr int BaseSwingTicks(std::string_view item) {
        const auto* spear = FindSpear(item);
        return spear ? spear->swingTicks : 6;
    }
}
