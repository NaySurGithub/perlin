#pragma once
#include <string_view>

namespace perlin::ui {
    // JSON UI names vary between vanilla and server packs. Only suppress
    // text backplates, never whole HUD widgets or their functional artwork.
    constexpr bool IsHudTextBackdrop(std::string_view name, std::string_view path) {
        const bool backdrop = name.contains("background") || name.ends_with("_bg") || name == "bg";
        if (!backdrop)
            return false;
        const auto textWidget = [](std::string_view s) {
            return s.contains("title") || s.contains("actionbar") || s.contains("action_bar") ||
                   s.contains("item_name") || s.contains("item_text") ||
                   s.contains("scoreboard") || s.contains("objective");
        };
        return textWidget(name) || textWidget(path);
    }

    constexpr bool IsContainerScreenBackdrop(std::string_view name) {
        return name == "screen_background" || name == "screen_bg" || name == "screen_dimmer" ||
               name == "screen_dim" || name == "screen_backdrop" || name == "black_background" ||
               name == "dark_background" || name == "dimming_background";
    }
}
