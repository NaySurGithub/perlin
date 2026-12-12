#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyText.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "network/java/JavaTarget.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "network/java/JavaWire.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "client/systems/multiplayer/java/shared/PacketSupport.hpp"

namespace perlin {
    using namespace java_session_detail;

    void GameSession::SelectJavaVersion(java::Version version) {
        // A session's protocol must not change after its connection has started.
        if (state != State::Disconnected || JavaTransport())
            return;
        if (auto selected = java::session::Create(version)) {
            StopChunkWorker();
            javaSession = std::move(selected);
        }
    }
    bool GameSession::ConnectJava(const std::string& host, uint16_t port) {
        if (Cancelled())
            return false;
        if (!javaPlay.authorize && !java::Loopback(host)) {
            FailConnect(
                "Select a verified Java Account before joining a remote Java server. Offline accounts are for local testing.");
            return false;
        }
        if (!javaSession) return false;
        const auto javaVersion = javaSession->Protocol();
        serverAddress = host + ":" + std::to_string(port);
        lastHost = host;
        lastPort = port;
        const auto* profile = java::FindVersion(javaVersion);
        if (!profile) {
            FailConnect("Unsupported Java protocol");
            return false;
        }
        gameVersion = std::string(profile->name);
        serverProtocol = static_cast<int>(javaVersion);
        netLevel.SetJavaProtocol(static_cast<uint32_t>(javaVersion));
        grantedRadius = chunkRadius;
        javaPlay.joined = false;
        javaPlay.skyLight = true;
        javaPlay.wireDimension = 0;
        ResetJavaPlayExtras(true);
        javaPlay.skinRequests.clear();
        javaPlay.skinQueue.clear();
        javaPlay.skinCache.clear();
        {
            std::lock_guard lock(crackMutex);
            crackStates.clear();
        }
        {
            std::lock_guard lock(tabMutex);
            tabPlayers.clear();
            javaTabHeader.clear();
            javaTabFooter.clear();
        }
        {
            std::lock_guard lock(attrMutex);
            javaPlay.movementAttribute = {};
            javaPlay.attackCooldown = {};
            ownFlagWords[0] &= ~(uint64_t(entity::flag::Gliding) | uint64_t(entity::flag::UsingItem));
            serverUsingItem = false;
            serverStoppedUsingItem = false;
        }
        javaPlay.sprintState = -1;
        javaPlay.blocksKnown.fill(false);
        javaPlay.creativeSnapshot = {};
        javaPlay.commandMinecarts.clear();
        javaPlay.appearanceCache.clear();
        javaSession->ResetMovement();
        javaPlay.position = {};
        javaPlay.sentSprint = javaPlay.sentSneak = false;
        javaPlay.sentHeldSlot = 0;
        javaPlay.sentViewDistance = -1;
        javaPlay.invulnerable = false;
        ridingUid = 0;
        ridingDriver = false;
        javaPassengerIndex = javaPassengerCount = 0;
        {
            std::lock_guard lock(worldExtraMutex);
            javaPlay.lookBlock.reset();
            javaPlay.recipes1122.clear();
            javaPlay.highlightedRecipes1122.clear();
            javaPlay.advancements1122.Clear();
            javaPlay.advancementTab1122.clear();
            javaPlay.recipeBookOpen1122 = javaPlay.recipeBookFilter1122 = false;
            javaPlay.lastRecipe1122.reset();
        }
        javaPlay.scoreIds.clear();
        javaPlay.teamWarningAt = {};
        {
            std::lock_guard lock(serverUi.mutex);
            javaPlay.teams.Clear();
            serverUi.bossBars.clear();
            javaPlay.bossIds.clear();
            javaPlay.bossSerial = 0;
            javaPlay.displayObjectives = {};
            serverUi.objectives.clear();
            serverUi.scoreValues.clear();
            serverUi.sidebarObjective.clear();
            serverUi.scoreboardCache.Invalidate();
        }
        {
            std::lock_guard lock(statusMutex);
            javaPlay.inventory = {};
            javaPlay.inventory.hasOffhand = IsJava1122();
            javaPlay.cooldowns1122.clear();
            javaPlay.slotViewCache = {};
            ResetJavaWindowLocked();
            javaPlay.serverClosed = false;
        }
        blockPalette.SetSequential(false);
        state = State::Connecting;
        Log("java", "connecting to {} (protocol {})", serverAddress, static_cast<int>(javaVersion));
        if (!javaSession->Open(host, port, playerName, javaPlay.authorize)) {
            FailConnect(JavaTransport()->Error().empty() ? "Invalid Java address or username"
                                                        : JavaTransport()->Error());
            return false;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!Cancelled() && state != State::InGame && state != State::Failed) {
            Update();
            if (std::chrono::steady_clock::now() > deadline) {
                FailConnect("Java world login timed out");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return !Cancelled() && state == State::InGame;
    }
    void GameSession::UpdateJava() {
        if (!JavaTransport() || state == State::Disconnected || state == State::Failed)
            return;
        JavaTransport()->Poll([this](uint32_t id, java::Reader& p) { return HandleJavaPacket(id, p); });
        if (JavaTransport()->GetState() == java::Connection::State::Play) {
            JavaInventoryPump();
            PumpJavaSkins();
        }
        const auto now = std::chrono::steady_clock::now();
        for (auto it = javaPlay.lightning.begin(); it != javaPlay.lightning.end();) {
            if (now >= it->second) {
                entities.RemoveRuntime(it->first);
                it = javaPlay.lightning.erase(it);
            } else
                ++it;
        }
        networkStats.txPackets = JavaTransport()->TxPackets();
        networkStats.txBytes = JavaTransport()->TxBytes();
        networkStats.rxBytes = JavaTransport()->RxBytes();
        networkStats.diagPackets = JavaTransport()->RxPackets();
        if (JavaTransport()->GetState() == java::Connection::State::Failed) {
            auto reason = Chat(JavaTransport()->Error());
            SetDisconnectInfo(-1, reason, true);
            FailConnect(reason);
            Log("java", "{}", reason);
        }
    }
    void GameSession::ResetJavaPlayExtras(bool newConnection) {
        javaPlay.cameraEntity = 0;
        SetJavaSleeping(runtimeId, false);
        for (const auto& [eid, at] : javaPlay.lightning)
            entities.RemoveRuntime(eid);
        javaPlay.lightning.clear();
        std::lock_guard lock(worldExtraMutex);
        javaPlay.border = {};
        javaPlay.combat = {};
        javaPlay.attachedRockets.clear();
        javaPlay.completion.reset();
        javaPlay.completionPending.reset();
        if (newConnection) {
            javaPlay.plugins = {};
            javaPlay.statistics.clear();
            serverUi.maps.clear();
        }
    }
    void GameSession::SetJavaSleeping(uint64_t eid, bool asleep) {
        if (eid == runtimeId) {
            std::lock_guard lock(attrMutex);
            const auto flag = proto::FlagsMetadataFlags2::Sleeping;
            if (asleep)
                ownFlagWords[1] |= flag;
            else
                ownFlagWords[1] &= ~static_cast<uint64_t>(flag);
            ownFlagWordsKnown[1] = true;
        }
        entities.SetSleeping(eid, asleep, true);
    }
    bool GameSession::SendStopSleeping() {
        if (!IsJava())
            return SendPlayerAction(6, 0, 0, 0, 0);
        java::Writer p;
        p.Var(static_cast<uint32_t>(runtimeId));
        p.Var(2);
        p.Var(0);
        return SendJava(0x0b, p);
    }
    bool GameSession::RequestJavaCompletion(const std::string& text) {
        if (!IsJava() || !Initialized() || text.empty() || text.size() > 1024)
            return false;
        {
            std::lock_guard lock(worldExtraMutex);
            if (javaPlay.completionPending)
                return false;
            javaPlay.completionPending = text;
            javaPlay.completion.reset();
        }
        std::optional<std::array<int, 3>> block;
        {
            std::lock_guard lock(worldExtraMutex);
            block = javaPlay.lookBlock;
        }
        java::Writer p;
        p.String(text);
        p.U8(block ? 1 : 0);
        if (block)
            p.Position((*block)[0], (*block)[1], (*block)[2]);
        if (SendJava(0x14, p))
            return true;
        std::lock_guard lock(worldExtraMutex);
        javaPlay.completionPending.reset();
        return false;
    }
    std::optional<std::pair<std::string, std::vector<std::string>>> GameSession::TakeJavaCompletion() {
        std::lock_guard lock(worldExtraMutex);
        auto result = std::move(javaPlay.completion);
        javaPlay.completion.reset();
        return result;
    }
    bool GameSession::RequestJavaStatistics() {
        return false;
    }
    // PlayerCapabilities follow the game type (WorldSettings.GameType.configurePlayerCapabilities).
    void GameSession::JavaApplyGameType(int type) {
        gameType = type;
        ApplyGameTypeAbilities(type);
        if (type == 1) {
            javaPlay.invulnerable = true;
        } else if (type == 6) {
            mayFly = true;
            isFlying = true;
            noClip = true;
            instabuild = false;
            javaPlay.invulnerable = true;
        } else {
            javaPlay.invulnerable = false;
        }
        ++abilitiesSeq;
    }
    bool GameSession::SendJava1122(const java::v1122::Packet& packet) {
        return IsJava1122() && javaSession->SendNative({static_cast<uint32_t>(packet.id), packet.body});
    }
    bool GameSession::SendJava(uint32_t id, const java::Writer& packet) {
        return javaSession && javaSession->SendShared(id, packet);
    }
    bool GameSession::ReadJavaEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type,
                                             bool player, bool living, std::vector<java::Metadata>& out) {
        return javaSession && javaSession->ReadMetadata(in, type, player, living || eid == runtimeId, out);
    }
    bool GameSession::HandleJavaPacket(uint32_t id, java::Reader& in) {
        if (!javaSession || !java::RegisteredPlay(javaSession->Protocol(), id, true))
            return false;
        id = javaSession->IncomingHandler(id);
        const bool handled = id >= 0x100 ? IsJava1122() && DecodeJava1122Packet(id, in)
                                        : DecodeJavaPacket(id, in);
        return handled && in.ok && in.Remaining() == 0;
    }
    bool GameSession::DecodeJavaPacket(uint32_t id, java::Reader& in) {
        switch (id) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x05:
        case 0x06:
        case 0x07:
        case 0x08:
        case 0x09:
        case 0x04:
            return DecodeJavaPlayerPacket(id, in);
        case 0x0a:
        case 0x0b:
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x18:
        case 0x19:
        case 0x1a:
        case 0x1b:
        case 0x1c:
        case 0x1d:
        case 0x1e:
        case 0x1f:
        case 0x20:
            return DecodeJavaEntitiesPacket(id, in);
        case 0x21:
        case 0x22:
        case 0x23:
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b:
        case 0x2c:
            return DecodeJavaWorldPacket(id, in);
        case 0x2d:
        case 0x2e:
        case 0x2f:
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
        case 0x38:
        case 0x39:
        case 0x3a:
        case 0x3b:
        case 0x3c:
        case 0x3d:
        case 0x3e:
        case 0x3f:
        case 0x43:
        case 0x44:
        case 0x45:
        case 0x47:
        case 0x48:
        case 0x40:
        case 0x41:
        case 0x42:
        case 0x49:
            return DecodeJavaInterfacePacket(id, in);
        default:
            return false;
        }
    }
}
