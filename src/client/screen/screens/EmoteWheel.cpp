#include "client/screen/screens/EmoteWheel.hpp"
#include "client/ui/SceneKit.hpp"

#include "util/Strings.hpp"
#include <algorithm>
#include <cmath>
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

        void FitLabel(SceneNode& node, int width, size_t letters, bool center) {
            if (letters * 6 <= static_cast<size_t>(width))
                return;
            node.kind = SceneNode::Text;
            node.align = center ? "center" : "left";
            node.size = std::clamp(8.f * width / (6.f * letters), 5.f, 8.f);
            node.y += (8.f - node.size) * .5f;
        }

        void Label(SceneBuilder& b, int x, int y, int w, const std::string& text,
                   const std::string& color = {}) {
            auto& node = kit::Label(b, x - w / 2, y - 4, w, "ctr nowrap", kit::Plain(text, color));
            FitLabel(node, w, text.size(), true);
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

    void EmoteMenu::Refilter() {
        ++revision;
        selected = Id::None;
        scroll = 0;
        results.clear();
        results.reserve(emotes::kCatalog.size());
        std::string needle = str::Lower(str::Trim(query));
        for (auto& c : needle)
            if (c == ' ' || c == '-')
                c = '_';
        for (const auto& clip : emotes::kCatalog)
            if (clip.key.contains(needle))
                results.push_back(&clip);
    }

    int EmoteMenu::Index() const {
        if (selected == Id::None)
            return -1;
        const auto found = std::ranges::find(results, emotes::Find(selected));
        return found == results.end() ? -1 : static_cast<int>(found - results.begin());
    }

    void EmoteMenu::Navigate(int delta, int rows) {
        if (results.empty())
            return;
        const int current = Index();
        const int first = delta < 0 ? scroll + rows - 1 : scroll;
        const int next = std::clamp(
            current >= 0 ? current + delta : (std::abs(delta) > 1 ? first + delta : first), 0, Count() - 1);
        selected = results[next]->id;
        scroll = std::clamp(scroll, next - rows + 1, next);
    }

    emotes::Id EmoteMenu::Activate(EmoteTarget target, emotes::Slots& slots) {
        const auto [part, index] = target;
        if (browsing && (part == Part::Search || part == Part::ResetSearch)) {
            searching = true;
            if (part == Part::ResetSearch) {
                query.clear();
                caret = selectionStart = selectionEnd = 0;
                Refilter();
            }
            return Id::None;
        }
        if (part != Part::None)
            searching = false;
        if (part == Part::PrevPage || part == Part::NextPage) {
            TurnPage(part == Part::NextPage ? 1 : -1);
            return Id::None;
        }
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
            Refilter();
        } else if (browsing && part == Part::Card) {
            if (const auto* clip = At(index))
                selected = clip->id;
        } else if (browsing && part == Part::Clear && selected != Id::None)
            std::ranges::replace(slots, selected, Id::None);
        else if (browsing && part == Part::Done)
            CloseGallery();
        return Id::None;
    }

    EmoteWheel::EmoteWheel(int w, int h) : width(w), height(h), cx(w / 2), cy(h / 2) {
        const int extent = std::min(w, h);
        // Half its fit-the-screen size (slots at least 40 gui px), centred on the screen, with the
        // browse row under it: [<] [Browse Emotes] [>], together as wide as the wheel.
        const int fit = std::max(0, std::min(extent / 4, (extent - 24) * 2 / 7));
        constexpr int kRow = 20, kMargin = 6;
        // Put the page number inside the wheel when the screen is too short for a footer.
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

        const int pw = std::clamp(w - 12, 176, 390), ph = std::clamp(h - 12, 136, 258);
        panel = {cx - pw / 2, h / 2 - ph / 2, pw, ph};
        const int divider = panel.x + std::max(106, pw * 54 / 100);
        const int top = panel.y + 27;
        const int content = ph - 60;
        clear = {panel.x + 7, panel.y + ph - 27, divider - panel.x - 10, 20};
        done = {divider + 3, clear.y, panel.x + pw - divider - 10, 20};
        const int cell = std::min((done.w - 6) / 3, (content - 6) / 3);
        Tiles(assignments, done.MidX(), top + content / 2, cell, cell + 3);
        search = {clear.x, panel.y + 5, clear.w, 18};
        const int nav = done.w >= 100 ? 20 : 14;
        galleryPrev = {done.x, search.y - 1, nav, 20};
        galleryNext = {done.x + done.w - nav, search.y - 1, nav, 20};
        reset = {search.x + search.w - 17, search.y + 1, 16, 16};
        rowHeight = pw < 240 ? 22 : 30;
        visibleRows = std::max(1, content / rowHeight);
        list = {clear.x, top, clear.w, visibleRows * rowHeight};
        track = {list.x + list.w - 6, list.y, 6, list.h};
    }

    int EmoteWheel::MaxScroll(const EmoteMenu& menu) const {
        return std::max(0, menu.Count() - visibleRows);
    }

    EmoteWheel::Box EmoteWheel::Thumb(const EmoteMenu& menu) const {
        const int max = MaxScroll(menu);
        if (!max)
            return {};
        const int thumb = std::max(8, track.h * visibleRows / menu.Count());
        return {track.x, track.y + (track.h - thumb) * std::clamp(menu.scroll, 0, max) / max, track.w, thumb};
    }

    int EmoteWheel::DragScroll(const EmoteMenu& menu, float y, float grab) const {
        const auto thumb = Thumb(menu);
        const float fraction = (y - track.y - grab) / std::max(1, track.h - thumb.h);
        return static_cast<int>(std::lround(std::clamp(fraction, 0.f, 1.f) * MaxScroll(menu)));
    }

    EmoteWheel::Box EmoteWheel::Card(int index, int scroll) const {
        const int row = index - scroll;
        if (row < 0 || row >= visibleRows)
            return {};
        // Leave room for the scrollbar when the list scrolls.
        constexpr int bar = 8;
        return {list.x, list.y + row * rowHeight, list.w - bar, rowHeight - 2};
    }

    EmoteTarget EmoteWheel::Hit(float x, float y, const EmoteMenu& menu,
                                const emotes::Slots& assigned) const {
        if (menu.pageCount > 1 && (menu.browsing ? galleryPrev : prev).Contains(x, y))
            return {Part::PrevPage};
        if (menu.pageCount > 1 && (menu.browsing ? galleryNext : next).Contains(x, y))
            return {Part::NextPage};
        if (menu.browsing) {
            if (done.Contains(x, y))
                return {Part::Done};
            if (clear.Contains(x, y) && menu.selected != Id::None &&
                std::ranges::find(assigned, menu.selected) != assigned.end())
                return {Part::Clear};
            if (!menu.query.empty() && reset.Contains(x, y))
                return {Part::ResetSearch};
            if (search.Contains(x, y))
                return {Part::Search};
            if (MaxScroll(menu) && track.Contains(x, y))
                return {Part::Scrollbar};
            if (list.Contains(x, y)) {
                const int row = menu.scroll + static_cast<int>(y - list.y) / rowHeight;
                if (menu.At(row) && Card(row, menu.scroll).Contains(x, y))
                    return {Part::Card, row};
            }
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
        doc.scene.nodes.reserve(menu.browsing ? 90 + visibleRows * 8 : 56);
        SceneBuilder b(doc.scene.nodes);
        const auto hot = [&](Part part, int i = 0) {
            return hover == EmoteTarget{part, i};
        };
        const auto number = std::to_string(menu.page + 1) + "/" + std::to_string(menu.pageCount);
        if (menu.browsing) {
            kit::Dim(b, width, height, 104);
            Frame(b, panel, "#09090bff", "#191b22ee");
            Frame(b, search, menu.searching || hot(Part::Search) ? "#ffffff" : "#767b87", "#0d0e12ff",
                  "emote.search");
            const int capacity = std::max(1, (search.w - 28) / 6);
            const size_t caret = menu.searching ? std::min(menu.caret, menu.query.size()) : 0;
            const size_t start = caret > static_cast<size_t>(capacity) ? caret - capacity : 0;
            std::string shown = menu.query.substr(start, capacity);
            if (menu.searching)
                shown.insert(caret - start, "|");
            if (menu.query.empty())
                shown += search.w > 120 ? "Search emotes" : "Search";
            auto runs = kit::Plain(shown, menu.query.empty() ? "#a2a7b4" : "#ffffff");
            if (menu.searching && menu.selectionStart != menu.selectionEnd) {
                const size_t a = std::clamp(menu.selectionStart, start, start + capacity) - start;
                const size_t b = std::clamp(menu.selectionEnd, start, start + capacity) - start;
                if (b > a) {
                    const size_t from = a + (menu.caret == menu.selectionStart ? 1 : 0);
                    runs = kit::Plain(shown.substr(0, from));
                    runs.push_back(kit::Plain(shown.substr(from, b - a)).front());
                    runs.back().background = "#3d6bffb4";
                    runs.push_back(kit::Plain(shown.substr(from + b - a)).front());
                }
            }
            kit::Label(b, search.x + 5, search.MidY() - 4, search.w - 8, "nowrap", std::move(runs));
            if (!menu.query.empty())
                Label(b, reset.MidX(), reset.MidY(), reset.w, "x",
                      hot(Part::ResetSearch) ? "#ffffff" : "#a2a7b4");
            const auto* pick = emotes::Find(menu.selected);
            if (menu.pageCount > 1) {
                Button(b, galleryPrev, "emote.prev", "<");
                Button(b, galleryNext, "emote.next", ">");
            }
            const int pageWidth = done.w - galleryPrev.w * 2 - 2;
            Label(b, done.MidX(), search.MidY(), pageWidth, pageWidth >= 66 ? "Page " + number : number);
            Frame(b, {list.x - 1, list.y - 1, list.w + 2, list.h + 2}, "#000000ff", "#0d0e12d0");
            if (!menu.Count())
                Label(b, list.MidX(), list.MidY(), list.w, "No matches", "#bdbfca");
            const int end = std::min(menu.Count(), menu.scroll + visibleRows);
            for (int i = menu.scroll; i < end; ++i) {
                const auto box = Card(i, menu.scroll);
                const auto& clip = *menu.At(i);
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
                const int text = thumb.x + thumb.w + 3;
                const auto slot = std::ranges::find(assigned, clip.id);
                const int available = box.x + box.w - text - (slot == assigned.end() ? 3 : 11);
                auto& name = kit::Label(b, text, box.MidY() - 4, available, "nowrap",
                                        kit::Plain(std::string(clip.name)));
                FitLabel(name, available, clip.name.size(), false);
                if (slot != assigned.end())
                    Label(b, box.x + box.w - 6, box.MidY(), 9, std::to_string(slot - assigned.begin() + 1),
                          "#acf88c");
            }
            if (const auto thumb = Thumb(menu); thumb.w) {
                kit::Rect(b, track.x, track.y, track.w, track.h, "#000000ff");
                kit::Rect(b, thumb.x, thumb.y, thumb.w, thumb.h, "#808080ff");
                kit::Rect(b, thumb.x, thumb.y, thumb.w - 1, thumb.h - 1, "#c0c0c0ff");
            }
            const int middle = assignments[3].MidY(), tile = assignments[3].w;
            if (tile >= 22 && pick) {
                Label(b, done.MidX(), middle - 5, tile, "Pick", "#acf88c");
                Label(b, done.MidX(), middle + 5, tile, "slot", "#acf88c");
            } else if (tile >= 20)
                Label(b, done.MidX(), middle, tile, "1 - 8", "#c3c7d0");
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
                const bool showName = clip && box.w >= static_cast<int>(clip->name.size()) * 4 + 3;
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
            if (highlighted && clip) {
                const int width = std::max(1, slots[4].x - slots[3].x - side - 2);
                const auto split = clip->name.find(' ');
                if (split != std::string_view::npos && clip->name.size() * 5 > static_cast<size_t>(width)) {
                    Label(b, cx, cy - 5, width, std::string(clip->name.substr(0, split)));
                    Label(b, cx, cy + 5, width, std::string(clip->name.substr(split + 1)));
                } else
                    Label(b, cx, cy, width, std::string(clip->name));
            }
        }
        if (showPage)
            Label(b, cx, browse.y + browse.h + 9, browse.w, "Page " + number);
        else if (hover.part != Part::Slot)
            Label(b, cx, cy, side, number);
        if (menu.pageCount > 1) {
            Button(b, prev, "emote.prev", "<");
            Button(b, next, "emote.next", ">");
        }
        Button(b, browse, "emote.browse", browse.w >= 82 ? "Browse Emotes" : "Browse");
        return doc;
    }
}
