#pragma once

#include "client/systems/model/EmoteCatalog.hpp"
#include "client/ui/Scene.hpp"

#include <array>

namespace perlin::ui {
    enum class EmotePart { None, Slot, Browse, Card, Clear, Done };

    struct EmoteTarget {
        EmotePart part = EmotePart::None;
        int index = 0;
        bool operator==(const EmoteTarget&) const = default;
    };

    struct EmoteMenu {
        bool browsing = false;
        emotes::Id selected = emotes::Id::None;
        bool operator==(const EmoteMenu&) const = default;

        // Only a populated slot on the play wheel can request network playback.
        emotes::Id Activate(EmoteTarget target, emotes::Slots& slots);
    };

    struct EmoteWheel {
        struct Box {
            int x = 0, y = 0, w = 0, h = 0;
            bool Contains(float px, float py) const {
                return px >= x && py >= y && px < x + w && py < y + h;
            }
            int MidX() const {
                return x + w / 2;
            }
            int MidY() const {
                return y + h / 2;
            }
        };

        int width, height, cx, cy, side;
        Box browse, panel, done, clear;
        std::array<Box, 8> slots, assignments;
        std::array<Box, emotes::kCatalog.size()> cards;

        EmoteWheel(int w, int h);
        EmoteTarget Hit(float x, float y, const EmoteMenu& menu, const emotes::Slots& assigned) const;
        Box Preview(std::size_t index, bool browsing) const;
        SceneDoc Build(const EmoteMenu& menu, const emotes::Slots& assigned, EmoteTarget hover) const;
    };
}
