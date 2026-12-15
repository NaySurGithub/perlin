#include "client/screen/screens/EmoteWheel.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/multiplayer/bedrock/Emote.hpp"

#include <chrono>
#include <cstdio>

using namespace perlin;
using namespace std::chrono_literals;

namespace {
    int failures = 0;

    void Check(bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", message);
            ++failures;
        }
    }

    void Layout(int w, int h) {
        using Part = ui::EmotePart;
        using Id = emotes::Id;
        const ui::EmoteWheel wheel(w, h);
        emotes::Slots assigned{Id::Wave};
        ui::EmoteMenu menu;
        const auto hit = [&](const ui::EmoteWheel::Box& box) {
            return wheel.Hit(box.MidX(), box.MidY(), menu, assigned);
        };
        const auto inside = [&](const ui::EmoteWheel::Box& box) {
            return box.x >= 0 && box.y >= 0 && box.x + box.w <= w && box.y + box.h <= h;
        };
        const auto doc = wheel.Build(menu, assigned, hit(wheel.slots[0]));
        Check(ui::SceneHasId(doc, "emote.wave") && ui::SceneHasText(doc, "Wave"), "active hover");
        Check(ui::SceneHasId(doc, "emote.browse"), "browse button is in the wheel");
        for (int i = 0; i < 8; ++i) {
            const auto box = wheel.slots[i];
            Check(inside(box) && ui::SceneHasText(doc, std::to_string(i + 1)), "numbered slots fit");
            Check((hit(box).part == Part::Slot) == (i == 0), "unused slots are inert");
            Check(!wheel.browse.Contains(box.MidX(), box.y) &&
                      !box.Contains(wheel.browse.MidX(), wheel.browse.y + wheel.browse.h - 1),
                  "browse clears slot 7");
            Check(inside(wheel.assignments[i]), "assignment grid fits");
        }
        Check(inside(wheel.cards[0]) && inside(wheel.clear) && inside(wheel.done), "gallery fits");
        Check(menu.Activate(hit(wheel.browse), assigned) == Id::None && menu.browsing, "open gallery");
        const auto gallery = wheel.Build(menu, assigned, {});
        Check(ui::SceneHasId(gallery, "emote.card.wave") && ui::SceneHasText(gallery, "Wave"),
              "library lists Wave");
        Check(menu.Activate(hit(wheel.cards[0]), assigned) == Id::None && menu.selected == Id::Wave,
              "select without playing");
        for (int i = 0; i < 8; ++i) {
            Check(menu.Activate(hit(wheel.assignments[i]), assigned) == Id::None, "assign without playing");
            Check(assigned[i] == Id::Wave && std::ranges::count(assigned, Id::Wave) == 1, "move to any slot");
        }
        Check(emotes::LoadSlots(emotes::SaveSlots(assigned)) == assigned, "persist moved slot");
        menu.Activate(hit(wheel.clear), assigned);
        Check(emotes::LoadSlots(emotes::SaveSlots(assigned)) == emotes::Slots{},
              "empty wheel stays empty after load");
        menu.Activate(hit(wheel.done), assigned);
        Check(!menu.browsing && hit(wheel.slots[7]).part == Part::None, "cleared slot cannot play");
        menu.Activate(hit(wheel.browse), assigned);
        Check(ui::SceneHasId(wheel.Build(menu, assigned, {}), "emote.card.wave"),
              "unequipped Wave is still available");
        menu.Activate(hit(wheel.cards[0]), assigned);
        menu.Activate(hit(wheel.assignments[5]), assigned);
        menu.Activate(hit(wheel.done), assigned);
        Check(menu.Activate(hit(wheel.slots[5]), assigned) == Id::Wave &&
                  menu.Activate({Part::Slot, 0}, assigned) == Id::None,
              "new assignment plays");
        Check(emotes::LoadSlots({"unknown", "wave", "wave"}) == emotes::Slots{Id::None, Id::Wave},
              "skip missing and duplicate clips");
    }

    void Packet() {
        constexpr uint64_t actor = (uint64_t{1} << 48) + 8;
        const auto wave = bedrock::WavePacket(actor);
        std::vector<uint8_t> bytes;
        net::WriteStream out(bytes);
        proto::Write(out, wave);
        net::ReadStream in(bytes.data(), bytes.size());
        proto::EmotePacket received;
        Check(proto::Read(in, received) && !in.remaining(), "packet round trip");
        Check(received.entityId == actor && received.emoteLengthTicks == 36 &&
                  received.emoteId == "63695168-0bda-5316-9e71-eb64a405dd7d" &&
                  received.flags == proto::EmotePacketFlags::MuteChat && received.xuid.empty() &&
                  received.platformId.empty(),
              "stable Wave packet and no extra identities");
        Check(bedrock::RemoteEmote(received, actor) == emotes::Id::None, "ignore self echo");
        Check(bedrock::RemoteEmote(received, 0) == emotes::Id::None, "ignore before local spawn");
        received.flags = static_cast<proto::EmotePacketFlags>(3);
        received.emoteLengthTicks = UINT32_MAX;
        Check(bedrock::RemoteEmote(received, 7) == emotes::Id::Wave, "server relay identifies Wave");
        received.emoteId += "x";
        Check(bedrock::RemoteEmote(received, 7) == emotes::Id::None, "unknown emotes ignored");
        net::ReadStream truncated(bytes.data(), bytes.size() - 1);
        Check(!proto::Read(truncated, received), "truncated packet rejected");
    }

    void Playback() {
        SimClock::EnterVirtual();
        entity::EntityTracker tracker;
        tracker.SetSelf(7, "self");
        tracker.AddPlayer(8, 80, "remote", "Player", {}, 0, 0, 0, 0, "");
        tracker.AddEntity(9, 90, "minecraft:cow", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        tracker.AddPlayer(11, 110, "java", "Player", {}, 0, 0, 0, 0, "", true);
        const auto start = SimClock::Now();
        const auto wave = emotes::Id::Wave;
        Check(!tracker.StartRemoteEmote(11, wave), "Java actors never play a Bedrock emote");
        Check(!tracker.StartRemoteEmote(7, wave) && !tracker.StartRemoteEmote(9, wave) &&
                  !tracker.StartRemoteEmote(10, wave),
              "ignore self, nonplayer and missing actors");
        Check(tracker.StartLocalEmote(wave) && tracker.StartRemoteEmote(8, wave), "independent playbacks");
        entity::Entity local, remote;
        tracker.CopyLocalAnimations(local);
        Check(tracker.Find(8, remote) && remote.emote.Active(start) && local.emote.Active(start),
              "renderer snapshots contain the emote");
        Check(emotes::Sample(local.emote, start).weight == 0 &&
                  emotes::Sample(remote.emote, start + 160ms).weight == .5f &&
                  emotes::Sample(remote.emote, start + 320ms).weight == 1,
              "smooth lift");
        Check(emotes::Sample(local.emote, start + 610ms).armRoll >
                  emotes::Sample(remote.emote, start + 900ms).armRoll,
              "arm swings back and forth");
        SimClock::Advance(1100);
        Check(!tracker.StartLocalEmote(wave) && !tracker.StartRemoteEmote(8, wave),
              "duplicates cannot restart an active emote");
        tracker.RemoveRuntime(8);
        tracker.AddPlayer(8, 81, "new", "Player", {}, 0, 0, 0, 0, "");
        Check(tracker.Find(8, remote) && !remote.emote.Active(SimClock::Now()), "no runtime ID reuse leak");
        SimClock::Advance(700);
        Check(emotes::Sample(local.emote, SimClock::Now()).weight == 0 && tracker.StartLocalEmote(wave),
              "local clip length controls expiry and permits replay");
        tracker.Clear();
        tracker.CopyLocalAnimations(local);
        Check(!local.emote.Active(SimClock::Now()), "world clear ends playback");
        SimClock::ExitVirtual();
    }
}

int main() {
    Layout(176, 136);
    Layout(436, 428);
    Layout(427, 240);
    Layout(240, 427);
    Layout(320, 180);
    Packet();
    Playback();
    return failures != 0;
}
