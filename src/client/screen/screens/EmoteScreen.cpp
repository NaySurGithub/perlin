#include "client/screen/screens/EmoteScreen.hpp"

#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/GuiViewport.hpp"
#include "util/Log.hpp"

#include <algorithm>

namespace perlin::screen {
    Claim EmoteScreen::Update(Frame& frame) {
        const bool opening = !IsOpen();
        if (opening && (!host.inputManager.Pressed(Action::Emotes) || host.input.TextMode()))
            return Claim::None;

        // Server forms, death, inventory and pause run first and can take over the overlay.
        if (host.screens.AnyOpen({Id::Form, Id::Death, Id::Inventory, Id::Pause, Id::Bed, Id::Asset}) ||
            host.chat.IsOpen()) {
            host.screens.Close(*this);
            return Claim::None;
        }
        auto& hud = frame.hud;
        auto* live = frame.live;
        const auto gui = ui::OverlayViewport(hud, frame.fbW, frame.fbH);
        if (!live || !live->CanPlayEmotes() || live->Player().Sleeping() ||
            host.hudState.mode == ui::GameMode::Spectator || gui.w < 176 || gui.h < 136) {
            if (!opening)
                CloseOverlay(host, hud, *this);
            return Claim::None;
        }
        using Part = ui::EmotePart;
        const bool resized = gui.w != wheel.width || gui.h != wheel.height || scale != gui.scale;
        if (opening || resized) {
            wheel = ui::EmoteWheel(gui.w, gui.h);
            scale = gui.scale;
            pressed = {};
        }
        if (opening) {
            menu = {};
            host.screens.Open(*this);
            openedAt = SimClock::Now();
            host.input.SetTextMode(true);
            CenterCursorForGui(host);
        }

        bool cancel = false;
        ui::EmoteTarget action;
        const Binding& binding = host.options.GetKey(Action::Emotes);
        for (const auto& key : host.inputManager.TakeTyped()) {
            if (key.character || key.repeat)
                continue;
            if (IsEscape(key)) {
                if (menu.browsing)
                    action = {Part::Done};
                else
                    cancel = true;
                break;
            }
            if ((key.mouse >= 0 && binding == Binding::MouseButton(key.mouse)) ||
                (key.mouse < 0 && binding == Binding::KeyboardKey(key.key))) {
                cancel = true;
                break;
            }
            if (key.key >= '1' && key.key <= '8')
                action = {Part::Slot, key.key - '1'};
            else if (key.key > Key::Keypad0 && key.key <= Key::Keypad0 + 8)
                action = {Part::Slot, key.key - Key::Keypad0 - 1};
            else if (key.key == Key::Tab)
                action = {menu.browsing ? Part::Done : Part::Browse};
            else if (key.key == Key::Delete && menu.browsing)
                action = {Part::Clear};
            else if (key.key == Key::Enter) {
                if (menu.browsing)
                    action = {menu.selected == emotes::Id::None ? Part::Card : Part::Done};
                else {
                    const auto first = std::ranges::find_if(slots, [](auto id) {
                        return id != emotes::Id::None;
                    });
                    if (first != slots.end())
                        action = {Part::Slot, static_cast<int>(first - slots.begin())};
                }
            }
        }
        const auto hit = [&](float x, float y) {
            return wheel.Hit(gui.ToGui(x), gui.ToGui(y), menu, slots);
        };
        for (const auto& event : host.inputManager.TakeGuiButtons()) {
            if (event.key != Mouse::Left)
                continue;
            if (event.type == InputEvent::MouseDown)
                pressed = hit(event.x, event.y);
            else if (event.type == InputEvent::MouseUp) {
                if (action.part == Part::None && pressed == hit(event.x, event.y))
                    action = pressed;
                pressed = {};
            }
        }
        const auto previous = menu;
        const auto before = slots;
        const auto play = cancel ? emotes::Id::None : menu.Activate(action, slots);
        // The gallery's emote list scrolls one row per wheel notch.
        if (menu.browsing) {
            if (const float wheelSteps = host.inputManager.Scroll(); wheelSteps != 0.0f)
                menu.scroll = std::clamp(menu.scroll - (wheelSteps > 0 ? 1 : -1), 0, wheel.MaxScroll());
            // Keyboard selection keeps the chosen emote in view.
            if (menu.selected != emotes::Id::None) {
                const auto at = std::ranges::find_if(emotes::kCatalog, [&](const auto& clip) {
                    return clip.id == menu.selected;
                });
                const int index = static_cast<int>(at - emotes::kCatalog.begin());
                if (index < static_cast<int>(emotes::kCatalog.size()) && previous.selected != menu.selected)
                    menu.scroll = std::clamp(menu.scroll, index - wheel.visibleRows + 1, index);
            }
        }
        if (cancel || play != emotes::Id::None) {
            CloseOverlay(host, hud, *this);
            if (!cancel)
                live->PlayEmote(play);
            return Claim::Frame;
        }
        if (slots != before)
            save();
        if (previous != menu)
            pressed = {};
        const auto hover = hit(host.input.MouseX(), host.input.MouseY());
        if (opening || resized || previous != menu || slots != before || hover != highlighted ||
            !hud.Overlay().HasOverlay()) {
            highlighted = hover;
            std::string error;
            if (!hud.Overlay().SetOverlay(wheel.Build(menu, slots, hover), error)) {
                Log("ui", "emote screen: {}", error);
                CloseOverlay(host, hud, *this);
                return Claim::Frame;
            }
        }
        // The pointer drives the native buttons' hover look (Browse, arrows, Clear slot, Done); the
        // overlay only redraws when the hovered control changes.
        hud.Overlay().MouseMove(gui.ToGui(host.input.MouseX()), gui.ToGui(host.input.MouseY()));
        hud.UpdateOverlay(frame.fbW, frame.fbH, host.options.guiScale);
        return Claim::Frame;
    }

    void EmoteScreen::DrawPreview(entity::EntityRenderer& renderer, const entity::Entity& self, double time,
                                  float dt) const {
        const auto count = menu.browsing ? wheel.cards.size() : slots.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto* animation = menu.browsing ? &emotes::kCatalog[i] : emotes::Find(slots[i]);
            if (!animation)
                continue;
            const auto preview = wheel.Preview(i, menu.browsing, menu.scroll);
            if (preview.w <= 0)
                continue; // scrolled out of the list
            const int size = preview.w * scale;
            const int clip[4] = {preview.x * scale, preview.y * scale, size, size};
            entity::Entity doll;
            doll.runtimeId = 0xFFFFFFFFFFFF0005ull + i;
            doll.type = "minecraft:player";
            doll.isPlayer = doll.isSelf = doll.onGround = true;
            doll.javaEdition = self.javaEdition;
            doll.skin = self.skin;
            doll.moveSerial = 1;
            const auto now = SimClock::Now();
            const auto cycle = std::chrono::milliseconds(animation->ticks * 50 + 200);
            doll.emote = {animation->id, now - ((now - openedAt) % cycle)};
            entity::EntityRenderer::FrameIn in;
            in.bedrockAnimations = host.options.bedrockAnimations;
            in.firstPerson = false;
            in.time = time;
            in.dt = dt;
            in.camera = doll.pos;
            renderer.RenderDoll(doll, in, clip[0] + size * .54f, clip[1] + size * .97f, size * .45f, clip,
                                0.f);
        }
    }
}
