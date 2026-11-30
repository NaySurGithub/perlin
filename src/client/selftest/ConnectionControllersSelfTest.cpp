#include "client/screen/screens/DisconnectController.hpp"
#include "client/screen/screens/LoadingController.hpp"
#include "client/selftest/Check.hpp"
#include "client/selftest/MovementProtocolFixtures.hpp"
#include "client/selftest/SelfTestGlobals.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/selftest/TestEnvironment.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/TexturePack.hpp"

#include <algorithm>
#include <bit>
#include <memory>

namespace {
    using namespace perlin;

    class FakeConnection final : public screen::ConnectionPorts {
    public:
        std::vector<std::string> calls;
        screen::ConnectionPorts::VersionOverride override;
        std::string hint;
        bool modHides = false;
        bool ready = false;
        BedrockSession* session = nullptr;

        int Count(const std::string& s) const { return static_cast<int>(std::count(calls.begin(), calls.end(), s)); }

        BedrockSession* Session() override { return session; }
        LevelRenderer* Level() override { return nullptr; }
        bool SessionReady() override { return ready; }
        void SetSessionReady(bool value) override {
            ready = value;
            calls.push_back("SetSessionReady");
        }
        std::string StatusHint() override { return hint; }
        bool OnlineThisRun() override { return false; }
        bool InSingleplayer() override { return false; }
        bool ReplayPlaying() override { return false; }
        bool ModHidesLoading() override { return modHides; }
        bool TakeLeaseJoinFailed() override { return false; }
        void PollLeaseJoin() override { calls.push_back("PollLeaseJoin"); }
        VersionOverride& Override() override { return override; }
        void Connect() override { calls.push_back("Connect"); }
        void LeaveToServerList(ui::Hud&) override { calls.push_back("LeaveToServerList"); }
        void StartAssetDownloads() override { calls.push_back("StartAssetDownloads"); }
        std::array<assets::Job*, 2> AssetJobs() override { return {nullptr, nullptr}; }
        void CloseGameplayScreens() override { calls.push_back("CloseGameplayScreens"); }
    };

    struct Rig {
        perlin::Options options;
        perlin::Input input;
        std::unique_ptr<RenderContext> noRenderer;
        ui::PanoramaBackdrop panorama{options, noRenderer, selftest::G().uiAssets, selftest::G().texturePack,
                                      selftest::G().serverPacks};
        screen::Manager screens;
        ui::ChatLog chat;
        screen::TitleScreen& titleScreen = screens.Emplace<screen::TitleScreen>(screen::Id::Title, screen::Traits{true});
        screen::LoadingScreen& loading = screens.Emplace<screen::LoadingScreen>(screen::Id::Loading, screen::Traits{true});
        screen::DisconnectScreen& disconnect =
            screens.Emplace<screen::DisconnectScreen>(screen::Id::Disconnect, screen::Traits{true});
        FakeConnection ports;
        screen::LoadingController loadingController{screen::LoadingController::Deps{
            loading, titleScreen, screens, input, options, chat, panorama, ports}};
        screen::DisconnectController disconnectController{screen::DisconnectController::Deps{
            disconnect, screens, input, options, chat, panorama, ports}};
        ui::Hud hud;
    };
}

namespace perlin::selftest {
    int ConnectionControllers(bool preview) {
        Checker t(preview ? "connection_controllers_preview_test" : "connection_controllers_test");
        TempDataDir data;

        if (!preview) {
            {
                Rig r;
                r.titleScreen.active = true;
                t.Check(!r.loadingController.Update(r.hud, 800, 600), "loading yields to the title screen");
                t.Check(!r.screens.IsOpen(screen::Id::Loading), "loading stays closed behind the title screen");
                t.Equal(r.ports.Count("CloseGameplayScreens"), 0, "no gameplay screens closed while title is up");
            }
            {
                Rig r;
                r.titleScreen.active = false;
                t.Check(r.loadingController.Update(r.hud, 800, 600), "loading takes the frame without a session");
                t.Check(r.screens.IsOpen(screen::Id::Loading), "loading screen opens");
                t.Check(r.loading.textMode && r.input.TextMode(), "loading enters text mode");
                t.Equal(r.ports.Count("CloseGameplayScreens"), 1, "gameplay screens closed once on open");
                t.Check(!r.loading.signature.empty(), "loading builds a signature");
                t.Check(r.loadingController.Update(r.hud, 800, 600), "second frame still loading");
                t.Equal(r.ports.Count("CloseGameplayScreens"), 1, "reopen does not repeat the close");
            }
            {
                Rig r;
                r.titleScreen.active = false;
                r.ports.hint = "hint-for-test";
                r.loadingController.Update(r.hud, 800, 600);
                t.Check(r.loading.signature.contains("hint-for-test"), "status hint reaches the loading text");
                r.ports.hint.clear();
                const std::string before = r.loading.signature;
                r.loadingController.Update(r.hud, 800, 600);
                t.Check(r.loading.signature != before, "changed text changes the signature");
                t.Check(!r.loading.signature.contains("hint-for-test"), "cleared hint disappears");
            }
            {
                Rig r;
                r.titleScreen.active = false;
                r.ports.modHides = true;
                t.Check(r.loadingController.Update(r.hud, 800, 600), "mod-hidden loading still owns the frame");
                t.Check(r.loading.modHidden, "mod hiding is recorded");
                t.Check(r.loading.signature.empty(), "mod-hidden loading keeps no signature");
                r.ports.modHides = false;
                r.loadingController.Update(r.hud, 800, 600);
                t.Check(!r.loading.modHidden && !r.loading.signature.empty(), "loading returns when the mod stops hiding it");
            }
            {
                BedrockSession session;
                session.BeginReplayMode("ticking-areas-load-status", 7, kBedrockProtocol);
                Rig r;
                r.titleScreen.active = false;
                r.ports.session = &session;
                r.ports.ready = true;
                const uint32_t tickingAreas = proto::TickingAreasLoadStatusPacket::kId;
                session.InjectIncoming(tickingAreas, {1});
                t.Check(!session.WaitingForTickingAreas(), "preload does not start before world loading");
                proto::StartGamePacket start;
                start.runtimeEntityId = 7;
                start.playerPosition = {0, 64, 0};
                session.InjectIncoming(start.kId, net::Encode(start));
                proto::PlayStatusPacket spawn;
                spawn.status = proto::PlayStatusPacketStatus::PlayerSpawn;
                session.InjectIncoming(spawn.kId, net::Encode(spawn));
                for (int x = -1; x <= 1; ++x)
                    for (int z = -1; z <= 1; ++z)
                        MovementProtocolTestAccess::SettleColumn(session, x, z);
                unsigned replies = 0;
                session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
                session.InjectIncoming(tickingAreas, {1});
                session.InjectIncoming(tickingAreas, {1});
                session.Update();
                r.loadingController.Update(r.hud, 800, 600);
                t.Check(session.WaitingForTickingAreas() && !session.Initialized() &&
                            r.loading.signature.contains("Waiting for ticking areas") && replies == 0,
                        "preload delays world entry and shows the ticking-areas loading message");

                session.InjectIncoming(tickingAreas, {0});
                t.Check(!session.WaitingForTickingAreas() && replies == 0,
                        "clearing preload resumes terrain loading without an immediate packet reply");
                session.Update();
                t.Check(session.Initialized(), "the ready world may initialize after preload clears");
                session.InjectIncoming(tickingAreas, {1});
                t.Check(!session.WaitingForTickingAreas(), "a completed loading stage is not re-entered");
                session.SetSentTap({});
            }
            {
                BedrockSession session;
                session.BeginReplayMode("server-stats", 7, kBedrockProtocol);
                unsigned replies = 0;
                session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
                auto sample = session.GetServerTiming();
                t.Check(sample.serverTime == 0 && sample.networkTime == 0,
                        "server and network timings start at zero");

                const auto id = proto::ServerStatsPacket::kId;
                session.InjectIncoming(id, {0x00, 0x00, 0x48, 0x41, 0x00, 0x00, 0x50, 0x40});
                sample = session.GetServerTiming();
                t.Check(sample.serverTime == 12.5f && sample.networkTime == 3.25f && replies == 0,
                        "ServerStats stores both little-endian floats before world setup without a reply");

                proto::StartGamePacket start;
                start.runtimeEntityId = 7;
                start.playerPosition = {0, 64, 0};
                session.InjectIncoming(start.kId, net::Encode(start));
                sample = session.GetServerTiming();
                t.Check(sample.serverTime == 12.5f && sample.networkTime == 3.25f,
                        "world setup preserves the client-instance timings");

                const unsigned repliesBeforeStats = replies;
                session.InjectIncoming(id, {0x00, 0x00, 0x80, 0x3f});
                sample = session.GetServerTiming();
                t.Check(sample.serverTime == 12.5f && sample.networkTime == 3.25f,
                        "an incomplete sample leaves both previous timings intact");

                session.InjectIncoming(id, {0x34, 0x12, 0xc0, 0x7f, 0x00, 0x00, 0x00, 0x80});
                sample = session.GetServerTiming();
                t.Check(std::bit_cast<uint32_t>(sample.serverTime) == 0x7fc01234 &&
                            std::bit_cast<uint32_t>(sample.networkTime) == 0x80000000 && replies == repliesBeforeStats,
                        "later samples replace both timings without changing their float bits or sending replies");
                session.SetSentTap({});
            }
            {
                Rig r;
                t.Check(!r.disconnectController.Update(r.hud, 800, 600), "no failure means no disconnect screen");
                t.Check(!r.screens.IsOpen(screen::Id::Disconnect), "disconnect stays closed");
                t.Check(!r.disconnect.textMode, "disconnect leaves text mode alone");
                t.Equal(r.ports.Count("CloseGameplayScreens"), 0, "no gameplay screens closed without a failure");
            }
        } else {
            {
                Rig r;
                r.titleScreen.active = false;
                t.Check(r.loadingController.Update(r.hud, 800, 600), "preview loading takes the frame");
                t.Check(r.screens.IsOpen(screen::Id::Loading), "preview loading opens");
                t.Check(r.loading.signature.contains("40%"), "preview progress is in the loading text");
                t.Check(r.loading.signature.contains("Downloading packs 3/25"), "preview pack count is in the loading text");
            }
            {
                Rig r;
                t.Check(r.disconnectController.Update(r.hud, 800, 600), "preview disconnect takes the frame");
                t.Check(r.screens.IsOpen(screen::Id::Disconnect), "preview disconnect opens");
                t.Check(r.disconnect.textMode && r.input.TextMode(), "disconnect enters text mode");
                t.Equal(r.ports.Count("CloseGameplayScreens"), 1, "gameplay screens closed once on disconnect");
                t.Check(r.disconnect.signature.contains("banned") || r.disconnect.signature.contains("Banned") ||
                            r.disconnect.signature.contains("You are banned"),
                        "ban message selects the banned presentation");
                t.Check(r.disconnect.signature.contains("55") || r.disconnect.signature.contains("disconnect.code"),
                        "disconnect reason code is shown");
                t.Equal(r.ports.Count("Connect"), 0, "preview never reconnects");
                t.Check(r.disconnectController.Update(r.hud, 800, 600), "second preview frame");
                t.Equal(r.ports.Count("CloseGameplayScreens"), 1, "second frame does not close screens again");
            }
        }
        return t.Finish();
    }
}
