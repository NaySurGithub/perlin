#include "client/features/packs/PackManager.hpp"
#include "client/selftest/Check.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/selftest/SelfTestGlobals.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/selftest/TestEnvironment.hpp"
#include "client/systems/multiplayer/BedrockSession.hpp"
#include "util/Paths.hpp"

#include <miniz.h>

#include <chrono>
#include <fstream>
#include <thread>

namespace {
    using namespace perlin;

    struct Rig {
        Options options;
        std::unique_ptr<RenderContext> renderer;
        std::unique_ptr<LevelRenderer> levelRenderer;
        std::unique_ptr<ui::Hud> hud;
        ui::HudState hudState;
        HandRenderer handRenderer;
        entity::EntityRenderer entityRenderer;
        audio::AudioEngine audioEngine;
        audio::SoundSystem sounds{audioEngine};
        ui::ChatLog chat;
        uint64_t ticks = 0;
        ShaderPackCache shaderPackCache;
        int stopHeld = 0, reloaded = 0, levelScreensReset = 0;
        std::vector<std::string> modPacks;
        packs::PackManager manager{packs::PackManager::Deps{
            options, selftest::G().uiAssets, selftest::G().texturePack, selftest::G().serverPacks,
            selftest::G().serverBlocks, selftest::G().jsonScreens, selftest::G().mcFont, selftest::G().shaderPack,
            selftest::G().blockPalette, selftest::G().lightRegistry, renderer, levelRenderer, hud, entityRenderer,
            handRenderer, hudState, audioEngine, sounds, chat, ticks, shaderPackCache, [this] { stopHeld++; },
            [this] { return modPacks; }, [this] { reloaded++; }, [this] { levelScreensReset++; }}};
    };

    void Pause(int ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }

    std::string MakeZip(const std::string& path) {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        mz_zip_archive zip{};
        mz_zip_writer_init_file(&zip, path.c_str(), 0);
        const std::string manifest = "{}";
        mz_zip_writer_add_mem(&zip, "manifest.json", manifest.data(), manifest.size(), MZ_DEFAULT_LEVEL);
        mz_zip_writer_add_mem(&zip, "textures/probe.txt", "x", 1, MZ_DEFAULT_LEVEL);
        mz_zip_writer_finalize_archive(&zip);
        mz_zip_writer_end(&zip);
        return path;
    }

    void Write(const std::string& path, const std::string& body) {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        std::ofstream(path, std::ios::binary) << body;
    }
}

namespace perlin::selftest {
    int PackManagerTest() {
        Checker t("pack_manager_test");
        TempDataDir data;
        const std::string packs = paths::DataDir() + "/texturepacks";
        const std::string shaders = paths::DataDir() + "/shaderpacks";

        {
            Rig r;
            r.options.texturePacks = {"a"};
            r.manager.CommitTexturePacks({"a"});
            t.Equal(r.reloaded, 0, "committing an unchanged stack reloads nothing");

            r.manager.CommitTexturePacks({"a", "b"});
            t.Equal(r.reloaded, 1, "committing a changed stack reloads resources once");
            t.Check(r.options.texturePacks == std::vector<std::string>({"a", "b"}), "options record the new stack");

            r.manager.CommitTexturePacks({});
            t.Equal(r.reloaded, 2, "clearing the stack reloads again");
            t.Check(r.options.texturePacks.empty(), "options record the empty stack");
        }
        {
            Rig r;
            r.options.texturePacks = {"missing_pack_that_does_not_exist"};
            r.manager.ApplyTexturePacks();
            t.Equal(r.reloaded, 1, "a missing pack still completes the reload with default textures");
            t.Check(!selftest::G().texturePack.Active(), "missing pack leaves no active layer");

            Write(packs + "/real/pack.mcmeta", "{}");
            Write(packs + "/real/assets/minecraft/textures/block/probe.png", "x");
            r.options.texturePacks = {"real"};
            r.modPacks = {"also_missing"};
            r.manager.ApplyTexturePacks();
            t.Equal(r.reloaded, 2, "mod packs are appended to the stack without breaking the reload");
        }
        {
            Rig r;
            r.options.shaderPack = "does_not_exist";
            r.manager.ApplyShaderPack();
            t.Check(r.manager.JavaPackPending().empty(), "a missing shader pack leaves nothing pending");

            Write(shaders + "/javapack/shaders/final.fsh", "void main(){}");
            r.options.shaderPack = "javapack";
            r.manager.ApplyShaderPack();
            t.Check(r.manager.JavaPackPending() == shaders + "/javapack", "a java shader pack is deferred until blocks load");

            r.options.shaderPack.clear();
            r.manager.ApplyShaderPack();
            t.Check(r.manager.JavaPackPending().empty(), "clearing the shader pack clears the pending pack");
        }
        {
            Rig r;
            Write(shaders + "/startuppack/shaders/final.fsh", "void main(){}");
            r.options.shaderPack = "startuppack";
            r.manager.PollJavaPack(nullptr);
            t.Check(r.manager.JavaPackPending().empty(), "polling without a renderer does nothing");
        }
        {
            Rig r;
            t.Check(!r.manager.TakeLevelUnloadPending(), "no unload pending initially");
            r.manager.RequestLevelUnload();
            t.Check(r.manager.TakeLevelUnloadPending(), "requested unload is reported");
            t.Check(!r.manager.TakeLevelUnloadPending(), "unload request is consumed once");

            selftest::G().serverPacks.Clear();
            r.manager.UnloadServerPacks(false);
            t.Check(!r.manager.TakeLevelUnloadPending(), "no server packs means no deferred unload");
            selftest::G().serverPacks.SetRoot(paths::DataDir() + "/serverpacks");
            selftest::G().serverPacks.Replace({{MakeZip(paths::DataDir() + "/zips/server.zip"), "serverpack", "key"}});
            t.Check(selftest::G().serverPacks.HasServerPacks(), "a server pack is mounted");
            r.manager.UnloadServerPacks(false);
            t.Check(r.manager.TakeLevelUnloadPending(), "server packs defer the unload to the level boundary");

            r.hudState.health = 5;
            r.manager.UnloadServerPacks(true);
            t.Equal(r.levelScreensReset, 1, "leaving resets level screens");
            t.Equal(r.stopHeld, 1, "leaving stops held-build");
            t.Check(!selftest::G().serverPacks.HasServerPacks(), "leaving clears mounted server packs");
            t.Check(r.hudState.health != 5, "leaving resets the hud state");
            t.Check(!r.levelRenderer, "leaving without a renderer does not recreate a level renderer");
        }
        {
            const std::string cache = paths::DataDir() + "/server-stack-cache";
            auto& serverPacks = selftest::G().serverPacks;
            serverPacks.Clear();
            serverPacks.SetRoot(paths::DataDir() + "/server-stack-extracted");
            const auto pinned = serverPacks.Directories();
            BedrockSession session;
            session.BeginReplayMode("resource-pack-stack", 0, kBedrockProtocol);
            session.SetPackDirectory(cache);
            proto::ResourcePacksInfoPacket offers;
            std::vector<std::string> uuids;
            for (uint8_t index : {uint8_t{1}, uint8_t{2}, uint8_t{3}}) {
                proto::TexturePackInfosEntry pack;
                pack.uuid.bytes[0] = index;
                pack.version = "1.0.0";
                uuids.push_back(PackDownloader::UuidString(pack.uuid));
                const auto zip = MakeZip(cache + "/" + uuids.back() + "_1.0.0.zip");
                pack.size = std::filesystem::file_size(zip);
                offers.texturePacks.push_back(std::move(pack));
            }
            session.InjectIncoming(offers.kId, net::Encode(offers));
            t.Equal(serverPacks.Directories(), pinned, "the download offer does not choose mounted packs");

            std::vector<uint32_t> replies;
            std::vector<std::vector<uint8_t>> cacheStatus;
            bool mountedBeforeReply = false;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                replies.push_back(id);
                if (id == proto::ClientCacheStatusPacket::kId)
                    cacheStatus.push_back(bytes);
                if (id == proto::ResourcePackClientResponsePacket::kId)
                    mountedBeforeReply = serverPacks.Directories().size() == pinned.size() + 2;
            });
            session.InjectIncoming(proto::ResourcePacksReadyForValidationPacket::kId, {});
            t.Check(replies.empty() && serverPacks.Directories() == pinned,
                    "incoming validation cannot finish negotiation before the resource pack stack arrives");
            proto::ResourcePackStackPacket stack;
            stack.resourcePacks = {{uuids[1], "1.0.0", ""}, {uuids[0], "1.0.0", ""},
                                   {uuids[2], "2.0.0", ""}};
            session.InjectIncoming(stack.kId, net::Encode(stack));
            const auto mounted = serverPacks.Directories();
            t.Check(mounted.size() == pinned.size() + 2 && mounted[pinned.size()].contains(uuids[1]) &&
                        mounted.back().contains(uuids[0]),
                    "only the selected UUIDs and versions mount, in packet order");
            t.Check(mountedBeforeReply && replies == std::vector<uint32_t>{proto::ResourcePackClientResponsePacket::kId},
                    "the selected stack mounts before completion without sending cache status");
            session.InjectIncoming(stack.kId, net::Encode(stack));
            session.InjectIncoming(proto::ResourcePacksReadyForValidationPacket::kId, {});
            session.InjectIncoming(proto::ClientCacheStatusPacket::kId, {1});
            t.Check(replies.size() == 1 && cacheStatus.empty(),
                    "pack validation, a duplicate stack and an incoming cache status do not advertise cache support");
            session.InjectIncoming(proto::PlayStatusPacket::kId, {0, 0, 0, 0});
            session.InjectIncoming(proto::PlayStatusPacket::kId, {0, 0, 0, 0});
            const uint8_t enabled = BlobCache::Instance().Usable() ? 1 : 0;
            t.Check(cacheStatus == std::vector<std::vector<uint8_t>>{{enabled}} && replies.size() == 2,
                    "login success advertises cache availability once as a single boolean byte");
            serverPacks.Clear();
        }
        {
            BedrockSession local;
            BedrockSession remote;
            local.TrackLocalResourcePacks(10, 20);
            local.BeginReplayMode("local-packs-validation", 7, kBedrockProtocol);
            remote.BeginReplayMode("remote-packs-validation", 7, kBedrockProtocol);
            const auto validationId = proto::ResourcePacksReadyForValidationPacket::kId;
            std::vector<std::vector<uint8_t>> sent;
            const auto capture = [&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id == validationId)
                    sent.push_back(body);
            };
            local.SetSentTap(capture);
            remote.SetSentTap(capture);
            local.NotifyResourcePacksLoaded(10, 21);
            t.Check(sent.empty(), "validation waits for an active local world");

            proto::StartGamePacket start;
            start.runtimeEntityId = 7;
            start.playerPosition = {0, 64, 0};
            local.InjectIncoming(start.kId, net::Encode(start));
            remote.InjectIncoming(start.kId, net::Encode(start));
            local.NotifyResourcePacksLoaded(10, 20);
            remote.NotifyResourcePacksLoaded(10, 21);
            t.Check(sent.empty(), "the previous pack revision and remote reloads send no validation");

            local.NotifyResourcePacksLoaded(10, 21);
            local.NotifyResourcePacksLoaded(10, 21);
            t.Check(sent == std::vector<std::vector<uint8_t>>{{}},
                    "the loaded local stack sends a single empty validation packet");
            local.NotifyResourcePacksLoaded(11, 21);
            t.Check(sent == std::vector<std::vector<uint8_t>>{{}, {}},
                    "a second completed local pack reload sends a new empty validation packet");
            local.SetSentTap({});
            remote.SetSentTap({});
        }
        {
            Rig r;
            r.options.hotReload = false;
            r.options.texturePacks = {"hot"};
            Write(packs + "/hot/a.txt", "one");
            for (int i = 0; i < 3; i++) {
                r.manager.PollHotReload();
                Pause(600);
            }
            t.Equal(r.reloaded, 0, "hot reload off never reloads");

            r.options.hotReload = true;
            r.manager.PollHotReload();
            Pause(600);
            r.manager.PollHotReload();
            Pause(600);
            r.manager.PollHotReload();
            Pause(600);
            r.manager.PollHotReload();
            Pause(600);
            t.Equal(r.reloaded, 0, "first stamp and an unchanged tree do not reload");

            Write(packs + "/hot/a.txt", "two, now longer");
            for (int i = 0; i < 4; i++) {
                r.manager.PollHotReload();
                Pause(600);
            }
            t.Check(r.reloaded >= 1, "a changed pack tree triggers a reload");
            const int after = r.reloaded;
            for (int i = 0; i < 4; i++) {
                r.manager.PollHotReload();
                Pause(600);
            }
            t.Equal(r.reloaded, after, "no further reloads after the change settles");
        }
        return t.Finish();
    }
}
