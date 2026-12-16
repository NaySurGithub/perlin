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

        // A native game button: vanilla button sprites, hover, click sound and a centred label.
        void Button(SceneBuilder& b, Box box, const char* id, const std::string& text, bool enabled = true) {
            kit::Button(b, id, box.x, box.y, box.w, kit::Plain(text), !enabled);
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
        // Half its fit-the-screen size (slots at least 40 gui px), centred on the screen, with the
        // browse row under it: [<] [Browse Emotes] [>], together as wide as the wheel.
        const int fit = std::max(0, std::min(extent / 4, (extent - 24) * 2 / 7));
        constexpr int kRow = 20, kMargin = 6;
        // The "Page 1" line under the row, dropped on screens too short for it.
        const int kPage = (h - (22 + kRow + 14 + 2 * kMargin)) * 2 / 7 >= 24 ? 14 : 0;
        showPage = kPage > 0;
        // The wheel is 3.5 slots tall; leave room for the browse row on short screens (its gap
        // clears the bottom row's slot numbers, which sit max(6, side / 9) below the slots).
        const int roomy = std::max(0, (h - (22 + kRow + kPage + 2 * kMargin)) * 2 / 7);
        side = std::min({fit, std::max(40, fit / 2), roomy});
        const int rowGap = std::max(6, side / 9) + 12;
        const int pitch = side + side / 4;
        const int reach = pitch + side - side / 2; // centre to the wheel's lower edge
        // Keep the wheel centred unless the browse row would leave the screen.
        cy = std::min(h / 2, h - kMargin - kPage - kRow - rowGap - reach);
        Tiles(slots, cx, cy, side, pitch);
        int left = slots[0].x, right = slots[0].x + slots[0].w, bottom = 0;
        for (const Box& slot : slots) {
            left = std::min(left, slot.x);
            right = std::max(right, slot.x + slot.w);
            bottom = std::max(bottom, slot.y + slot.h);
        }
        const int arrow = right - left >= 110 ? 20 : 14, gap = 2; // narrower arrows on tiny screens
        const int rowY = bottom + rowGap;
        prev = {left, rowY, arrow, kRow};
        browse = {prev.x + arrow + gap, rowY, right - left - 2 * (arrow + gap), kRow};
        next = {browse.x + browse.w + gap, rowY, arrow, kRow};

        // The gallery panel, a little larger than before.
        const int pw = std::clamp(w - 12, 176, 356), ph = std::clamp(h - 12, 136, 228);
        panel = {cx - pw / 2, h / 2 - ph / 2, pw, ph}; // centred on the screen, not the wheel
        const int half = pw / 2;
        const int content = ph - 56;
        const int mid = panel.y + 22 + content / 2;
        const int cell = std::min((half - 20) / 3, (content - 6) / 3);
        Tiles(assignments, cx + half / 2, mid, cell, cell + 3);
        // Left half: a scrolling list, one emote per row (preview, name, slot).
        list = {panel.x + 7, panel.y + 22, half - 10, content};
        rowHeight = 30;
        visibleRows = std::max(1, list.h / rowHeight);
        for (int i = 0; i < static_cast<int>(cards.size()); ++i)
            cards[i] = Card(i, 0);
        clear = {panel.x + 7, panel.y + ph - 27, half - 10, 20};
        done = {cx + 3, clear.y, half - 10, 20};
    }

    int EmoteWheel::MaxScroll() const {
        return std::max(0, static_cast<int>(cards.size()) - visibleRows);
    }

    EmoteWheel::Box EmoteWheel::Card(int index, int scroll) const {
        const int row = index - scroll;
        if (row < 0 || row >= visibleRows)
            return {};
        // Leave room for the scrollbar when the list scrolls.
        const int bar = MaxScroll() > 0 ? 8 : 0;
        return {list.x, list.y + row * rowHeight, list.w - bar, rowHeight - 2};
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
                if (Card(i, menu.scroll).Contains(x, y))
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

    EmoteWheel::Box EmoteWheel::Preview(std::size_t index, bool browsing, int scroll) const {
        if (browsing) {
            const Box row = Card(static_cast<int>(index), scroll);
            if (row.w <= 0)
                return {};
            return {row.x + 1, row.y + 1, row.h - 2, row.h - 2};
        }
        const Box box = slots[index];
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
            // The emote list: an inset well with one item row per emote.
            Frame(b, {list.x - 1, list.y - 1, list.w + 2, list.h + 2}, "#000000ff", "#0d0e12d0");
            for (int i = 0; i < static_cast<int>(cards.size()); ++i) {
                const auto box = Card(i, menu.scroll);
                if (box.w <= 0)
                    continue;
                const auto& clip = emotes::kCatalog[i];
                const bool selected = clip.id == menu.selected;
                Frame(b, box,
                      hot(Part::Card, i) ? "#ffffffff"
                      : selected         ? "#94ef68ff"
                                         : "#5d606cff",
                      selected             ? "#29432bff"
                      : hot(Part::Card, i) ? "#434855ff"
                                           : "#2a2d37ff",
                      "emote.card." + std::string(clip.key));
                // Preview square (the doll is drawn into it), then the name and its slot.
                const Box thumb{box.x + 1, box.y + 1, box.h - 2, box.h - 2};
                kit::Rect(b, thumb.x, thumb.y, thumb.w, thumb.h, "#00000055");
                const int text = thumb.x + thumb.w + 5;
                kit::Label(b, text, box.MidY() - 4, box.x + box.w - text - 4, "nowrap",
                           kit::Plain(std::string(clip.name)));
                const auto slot = std::ranges::find(assigned, clip.id);
                if (slot != assigned.end())
                    kit::Label(b, box.x + box.w - 22, box.MidY() - 4, 18, "ctr nowrap",
                               kit::Plain(std::to_string(slot - assigned.begin() + 1), "#acf88c"));
            }
            if (const int most = MaxScroll(); most > 0) {
                // Vanilla-style scrollbar: dark track, grey bevelled thumb.
                const Box track{list.x + list.w - 6, list.y, 6, list.h};
                kit::Rect(b, track.x, track.y, track.w, track.h, "#000000ff");
                const int total = static_cast<int>(cards.size());
                const int thumbH = std::max(8, track.h * visibleRows / total);
                const int thumbY = track.y + (track.h - thumbH) * std::clamp(menu.scroll, 0, most) / most;
                kit::Rect(b, track.x, thumbY, track.w, thumbH, "#808080ff");
                kit::Rect(b, track.x, thumbY, track.w - 1, thumbH - 1, "#c0c0c0ff");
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
            Button(b, clear, "emote.clear", "Clear slot", equipped);
            Button(b, done, "emote.done", "Done");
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
                Label(b, cx, cy, side * 3 / 2, std::string(clip->name));
        }
        // The page shows under the browse row (the first is the only one for now: its arrows are off).
        if (showPage)
            Label(b, cx, browse.y + browse.h + 9, browse.w, "Page 1");
        Button(b, prev, "emote.prev", "<", false);
        Button(b, next, "emote.next", ">", false);
        Button(b, browse, "emote.browse", browse.w >= 82 ? "Browse Emotes" : "Browse");
        return doc;
    }
}
