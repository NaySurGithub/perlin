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
        int scroll = 0; // first emote row shown in the gallery list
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
        Box browse, prev, next, panel, done, clear, list;
        std::array<Box, 8> slots, assignments;
        // Gallery rows at scroll 0 (one emote per row); Card() places them for a scroll position.
        std::array<Box, emotes::kCatalog.size()> cards;
        int rowHeight = 0, visibleRows = 0;
        bool showPage = true; // "Page 1" under the browse row

        EmoteWheel(int w, int h);
        EmoteTarget Hit(float x, float y, const EmoteMenu& menu, const emotes::Slots& assigned) const;
        // The gallery row of emote `index` at `scroll`; empty (w = 0) when scrolled out of view.
        Box Card(int index, int scroll) const;
        int MaxScroll() const;
        // The square a preview doll is drawn in; empty when that row is not visible.
        Box Preview(std::size_t index, bool browsing, int scroll = 0) const;
        SceneDoc Build(const EmoteMenu& menu, const emotes::Slots& assigned, EmoteTarget hover) const;
    };
}
