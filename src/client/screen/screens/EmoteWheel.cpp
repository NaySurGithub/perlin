#include "client/screen/screens/EmoteWheel.hpp"
#include "client/ui/SceneKit.hpp"

#include <algorithm>
#include <string>

namespace perlin::ui {
    namespace {
        using Box = EmoteWheel::Box;
        using Part = EmotePart;
        using Id = emotes::Id;
        constexpr std::array<int, 8> cols{-1, 0, 1, -1, 1, -1, 0, 1};
        constexpr std::array<int, 8> rows{-1, -1, -1, 0, 0, 1, 1, 1};

        void Tiles(std::array<Box, 8>& boxes, int x, int y, int size, int pitch) {
            for (std::size_t i = 0; i < boxes.size(); ++i)
                boxes[i] = {x + cols[i] * pitch - size / 2, y + rows[i] * pitch - size / 2, size, size};
        }

        void Label(SceneBuilder& b, int x, int y, int w, const std::string& text,
                   const std::string& color = {}) {
            kit::Label(b, x - w / 2, y - 4, w, "ctr nowrap", kit::Plain(text, color));
        }

        void Frame(SceneBuilder& b, Box box, const char* edge, const char* fill, const std::string& id = {}) {
            const auto [x, y, w, h] = box;
            kit::Rect(b, x, y, w, 1, edge);
            kit::Rect(b, x, y + h - 1, w, 1, edge);
            kit::Rect(b, x, y + 1, 1, h - 2, edge);
            kit::Rect(b, x + w - 1, y + 1, 1, h - 2, edge);
            kit::Rect(b, x + 1, y + 1, w - 2, h - 2, fill, "auto", {}, id);
        }

        void Button(SceneBuilder& b, Box box, const char* id, const std::string& text, bool hot,
                    bool enabled = true) {
            Frame(b, box, hot && enabled ? "#ffffffff" : "#0a0a0cff",
                  !enabled ? "#25252afa"
                  : hot    ? "#36842dff"
                           : "#51535df5",
                  id);
            kit::Rect(b, box.x + 1, box.y + 1, box.w - 2, 1, "#ffffff42");
            kit::Rect(b, box.x + 1, box.y + box.h - 3, box.w - 2, 2, "#00000062");
            Label(b, box.MidX(), box.MidY() - 1, box.w, text, enabled ? "#ffffff" : "#95969c");
        }
    }

    emotes::Id EmoteMenu::Activate(EmoteTarget target, emotes::Slots& slots) {
        const auto [part, index] = target;
        if (part == Part::Slot && index >= 0 && index < static_cast<int>(slots.size())) {
            if (!browsing)
                return slots[index];
            if (selected != Id::None) {
                // Move the clip, swapping with the previous occupant when possible.
                auto previous = std::ranges::find(slots, selected);
                if (previous != slots.end())
                    std::swap(*previous, slots[index]);
                else
                    slots[index] = selected;
            } else
                selected = slots[index];
        } else if (!browsing && part == Part::Browse) {
            browsing = true;
            selected = Id::None;
        } else if (browsing && part == Part::Card && index >= 0 &&
                   index < static_cast<int>(emotes::kCatalog.size()))
            selected = emotes::kCatalog[index].id;
        else if (browsing && part == Part::Clear && selected != Id::None)
            std::ranges::replace(slots, selected, Id::None);
        else if (browsing && part == Part::Done)
            *this = {};
        return Id::None;
    }

    EmoteWheel::EmoteWheel(int w, int h) : width(w), height(h), cx(w / 2), cy(h / 2) {
        const int extent = std::min(w, h);
        side = std::max(0, std::min(extent / 4, (extent - 24) * 2 / 7));
        Tiles(slots, cx, cy, side, side + side / 4);
        const int bw = side >= 60 ? 86 : 44;
        browse = {cx - bw / 2, cy + std::max(6, side / 7), bw, 17};

        const int pw = std::clamp(w - 12, 164, 312), ph = std::clamp(h - 12, 126, 198);
        panel = {cx - pw / 2, cy - ph / 2, pw, ph};
        const int half = pw / 2;
        const int content = ph - 52;
        const int mid = panel.y + 22 + content / 2;
        const int cell = std::min((half - 20) / 3, (content - 6) / 3);
        Tiles(assignments, cx + half / 2, mid, cell, cell + 3);
        const int columns = std::min<int>(2, emotes::kCatalog.size());
        const int tile = std::min((half - 12) / columns - 3, content - 16);
        for (int i = 0; i < static_cast<int>(cards.size()); ++i)
            cards[i] = {cx - half / 2 - (columns * (tile + 3) - 3) / 2 + i % columns * (tile + 3),
                        mid - (tile + 16) / 2 + i / columns * (tile + 19), tile, tile + 16};
        clear = {panel.x + 7, panel.y + ph - 24, half - 10, 18};
        done = {cx + 3, clear.y, half - 10, 18};
    }

    EmoteTarget EmoteWheel::Hit(float x, float y, const EmoteMenu& menu,
                                const emotes::Slots& assigned) const {
        if (menu.browsing) {
            if (done.Contains(x, y))
                return {Part::Done};
            if (clear.Contains(x, y) && menu.selected != Id::None &&
                std::ranges::find(assigned, menu.selected) != assigned.end())
                return {Part::Clear};
            for (int i = 0; i < static_cast<int>(cards.size()); ++i)
                if (cards[i].Contains(x, y))
                    return {Part::Card, i};
        } else if (browse.Contains(x, y))
            return {Part::Browse};
        const auto& tiles = menu.browsing ? assignments : slots;
        for (int i = 0; i < static_cast<int>(tiles.size()); ++i)
            if (tiles[i].Contains(x, y) &&
                (assigned[i] != Id::None || (menu.browsing && menu.selected != Id::None)))
                return {Part::Slot, i};
        return {};
    }

    EmoteWheel::Box EmoteWheel::Preview(std::size_t index, bool browsing) const {
        Box box = browsing ? cards[index] : slots[index];
        return {box.x + 1, box.y + 1, box.w - 2, box.w - 2};
    }

    SceneDoc EmoteWheel::Build(const EmoteMenu& menu, const emotes::Slots& assigned,
                               EmoteTarget hover) const {
        SceneDoc doc;
        SceneBuilder b(doc.scene.nodes);
        const auto hot = [&](Part part, int i = 0) {
            return hover == EmoteTarget{part, i};
        };
        if (menu.browsing) {
            kit::Dim(b, width, height, 104);
            Frame(b, panel, "#09090bff", "#191b22ee");
            const int left = clear.MidX(), right = done.MidX();
            Label(b, left, panel.y + 11, clear.w, "My Emotes");
            Label(b, right, panel.y + 11, done.w,
                  menu.selected == Id::None ? "Pick an emote" : "Pick a slot");
            for (int i = 0; i < static_cast<int>(cards.size()); ++i) {
                const auto& clip = emotes::kCatalog[i];
                const auto box = cards[i];
                const bool selected = clip.id == menu.selected;
                Frame(b, box,
                      hot(Part::Card, i) ? "#ffffffff"
                      : selected         ? "#94ef68ff"
                                         : "#686c78ff",
                      selected             ? "#29432bff"
                      : hot(Part::Card, i) ? "#434855ff"
                                           : "#30333eff",
                      "emote.card." + std::string(clip.key));
                const auto slot = std::ranges::find(assigned, clip.id);
                if (slot != assigned.end())
                    Label(b, box.x + 9, box.y + 9, 14, std::to_string(slot - assigned.begin() + 1),
                          "#acf88c");
                kit::Rect(b, box.x + 1, box.y + box.w, box.w - 2, 15, "#00000070");
                Label(b, box.MidX(), box.y + box.w + 7, box.w, std::string(clip.name));
            }
            for (int i = 0; i < static_cast<int>(assignments.size()); ++i) {
                const auto box = assignments[i];
                const auto* clip = emotes::Find(assigned[i]);
                Frame(b, box,
                      hot(Part::Slot, i) ? "#ffffffff"
                      : clip             ? "#94ef68ff"
                                         : "#60616bff",
                      hot(Part::Slot, i) ? "#4a525fff"
                      : clip             ? "#28452cff"
                                         : "#101218cc");
                const bool showName = clip && box.w >= 26;
                Label(b, box.MidX(), box.MidY() - (showName ? 6 : 0), box.w, std::to_string(i + 1));
                if (showName)
                    Label(b, box.MidX(), box.MidY() + 6, box.w, std::string(clip->name), "#acf88c");
            }
            const bool equipped =
                menu.selected != Id::None && std::ranges::find(assigned, menu.selected) != assigned.end();
            Button(b, clear, "emote.clear", "Clear slot", hot(Part::Clear), equipped);
            Button(b, done, "emote.done", "Done", hot(Part::Done));
            return doc;
        }
        const int gap = std::max(6, side / 9);
        for (int i = 0; i < static_cast<int>(slots.size()); ++i) {
            const auto box = slots[i];
            const auto* clip = emotes::Find(assigned[i]);
            const bool highlighted = hot(Part::Slot, i);
            Frame(b, box, highlighted ? "#ffffffff" : "#101014ce", highlighted ? "#4044547a" : "#07080d82",
                  clip ? "emote." + std::string(clip->key) : "");
            Label(b, box.MidX() + cols[i] * (side / 2 + gap), box.MidY() + rows[i] * (side / 2 + gap), side,
                  std::to_string(i + 1));
            if (highlighted && clip)
                Label(b, cx, cy - std::max(12, side / 4), side, std::string(clip->name));
        }
        // The first page is the only one for now.
        const int radius = std::clamp(side / 16, 3, 7);
        for (int sign : {-1, 1}) {
            for (int shadow : {1, 0}) {
                for (int i = 0; i <= radius; ++i) {
                    const int x = cx + sign * (side / 2 - i);
                    kit::Rect(b, x + shadow, cy - i + shadow, 1, 2 * i + 1,
                              shadow ? "#16161999" : "#c2c2c2a0");
                }
            }
        }
        Label(b, cx, cy, side, "1");
        Button(b, browse, "emote.browse", browse.w > 50 ? "Browse Emotes" : "Browse", hot(Part::Browse));
        return doc;
    }
}
