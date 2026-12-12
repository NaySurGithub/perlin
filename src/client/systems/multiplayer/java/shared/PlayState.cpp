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
    void GameSession::ResetJavaConnection() {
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

}
