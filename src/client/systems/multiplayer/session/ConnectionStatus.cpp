#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    void GameSession::SetSentTap(SentTap t) {
        std::lock_guard<std::mutex> lk(observers.tapMutex);
        observers.sentTap = std::move(t);
        observers.sentTapActive.store(static_cast<bool>(observers.sentTap), std::memory_order_release);
    }

    void GameSession::BeginReplayMode(const std::string& name, uint64_t localRuntimeId, int protocol) {
        cameraEffects.Reset();
        ResetPlayerAbilities();
        ResetPlayerAttributes();
        playerState.chargedItemUseReset = false;
        playerState.serverUsingItem = false;
        playerState.serverStoppedUsingItem = false;
        {
            std::lock_guard lock(statusMutex);
            ++inventoryState.itemStateRevision;
            inventoryState.itemSlotRevisions.fill(0);
            inventoryState.itemCooldownRevisions.clear();
            inventoryState.itemCooldowns.Clear();
            ResetContainerStateLocked();
            ForgetInventoryRequestsLocked(false);
        }
        observers.replayMode = true;
        playerName = name;
        motionState.runtimeId = localRuntimeId;
        connectionState.serverProtocol = protocol;
        connectionState.shieldItemId = -1;
        net::context::SetProtocol(protocol);
        state = State::InGame;
        netLevel.EnableUndo(static_cast<size_t>(768) << 20);
    }

    void GameSession::AdoptWorld(GameSession& old) {
        if (&old == this)
            return;
        old.WaitChunkWorkIdle();
        std::scoped_lock commitLock(chunkPipeline.commitMutex, old.chunkPipeline.commitMutex);
        CancelQueuedChunkWork();
        old.CancelQueuedChunkWork();
        netLevel.TakeFrom(old.netLevel);
        blockEntities.TakeFrom(old.blockEntities);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        old.chunkPipeline.loadOrder.Synchronize(old.netLevel.IngestGeneration());
        chunkPipeline.changes.clear();
        old.chunkPipeline.changes.clear();
    }

    void GameSession::WaitChunkWorkIdle() {
        std::unique_lock lock(chunkPipeline.mutex);
        // Replay callers need a bounded wait, but no polling or sleeps.
        chunkPipeline.completionCv.wait_for(lock, std::chrono::seconds(2), [&] {
            return chunkPipeline.in.empty() && !chunkPipeline.busy;
        });
    }

    void GameSession::ReplayEpoch(int64_t epoch) {
        if (epoch == netLevel.Epoch())
            return;
        WaitChunkWorkIdle();
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        netLevel.SetEpoch(epoch);
    }

    bool GameSession::ReplayCanRewind(int64_t epoch) const {
        return netLevel.CanRewindTo(epoch);
    }

    bool GameSession::ReplayRewindWorld(int64_t epoch) {
        WaitChunkWorkIdle();
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        bool rewound = false;
        {
            // Enqueue must not observe the new generation before obsolete
            // queued packets have been cancelled.
            std::lock_guard queueLock(chunkPipeline.mutex);
            rewound = netLevel.RewindTo(epoch);
            if (rewound) {
                chunkPipeline.in.clear();
                chunkPipeline.queuedBytes = 0;
                ++chunkPipeline.cancellation;
                chunkPipeline.completed = chunkPipeline.submitted;
            }
        }
        if (rewound) {
            chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
            chunkPipeline.changes.clear();
            chunkPipeline.completionCv.notify_all();
        }
        return rewound;
    }

    bool GameSession::IsReplay() const {
        return observers.replayMode;
    }

    void GameSession::ReplaySelectSlot(int slot) {
        std::lock_guard lock(statusMutex);
        inventory.selected = std::clamp(slot, 0, 8);
    }

    void GameSession::TakeReplayClientEvents(std::vector<ReplayClientEvent>& out) {
        out.insert(out.end(), observers.replayClientEvents.begin(), observers.replayClientEvents.end());
        observers.replayClientEvents.clear();
    }

    bool GameSession::ChunkWorkIdle() {
        std::lock_guard<std::mutex> lk(chunkPipeline.mutex);
        return chunkPipeline.in.empty() && !chunkPipeline.busy;
    }

    std::string GameSession::ServerAddress() const {
        return connectionState.serverAddress;
    }

    std::string GameSession::GameVersion() const {
        return connectionState.gameVersion;
    }

    GameSession::State GameSession::GetState() const {
        return state;
    }

    PackDownloader::Progress GameSession::PackProgress() const {
        return connectionState.packs.GetProgress();
    }

    std::string GameSession::LastError() const {
        return lastError;
    }

    GameSession::DisconnectInfo GameSession::GetDisconnectInfo() const {
        std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
        return connectionState.disconnectInfo;
    }

    int GameSession::ServerProtocol() const {
        return connectionState.serverProtocol;
    }

    bool GameSession::MayFly() const {
        return playerState.mayFly;
    }

    bool GameSession::Instabuild() const {
        return playerState.instabuild;
    }

    bool GameSession::MayMine() const {
        return playerState.mayMine;
    }

    bool GameSession::TakeChargedItemUseReset() {
        return playerState.chargedItemUseReset.exchange(false);
    }

    bool GameSession::TakeServerStoppedUsingItem() {
        return playerState.serverStoppedUsingItem.exchange(false);
    }

    bool GameSession::IsFlying() const {
        return playerState.isFlying;
    }

    uint32_t GameSession::AbilitiesSeq() const {
        return playerState.abilitiesSeq;
    }

    void GameSession::ApplyGameTypeAbilities(int worldGameType) {
        const int mode = playerState.gameType.load();
        const int type = mode == 5 ? worldGameType : mode;
        if (type == 1) {
            playerState.mayFly = true;
            playerState.instabuild = true;
            playerState.noClip = false;
        } else if (type == 0 || type == 2) {
            playerState.mayFly = false;
            playerState.instabuild = false;
            playerState.isFlying = false;
            playerState.noClip = false;
        }
    }

    bool GameSession::Invisible() const {
        std::lock_guard lock(playerState.attrMutex);
        return (playerState.ownFlagWords[0] & (1ull << 5)) != 0;
    }

    bool GameSession::Sleeping() const {
        std::lock_guard lock(playerState.attrMutex);
        return (playerState.ownFlagWords[1] & proto::FlagsMetadataFlags2::Sleeping) != 0 ||
               (playerState.ownPlayerFlags & 2) != 0;
    }

    bool GameSession::ServerGliding() const {
        std::lock_guard<std::mutex> lk(playerState.attrMutex);
        return ((playerState.ownFlagWords[0] >> 32) & 1ull) != 0;
    }

    bool GameSession::PushTowardsClosestSpace() const {
        std::lock_guard<std::mutex> lk(playerState.attrMutex);
        return (playerState.ownFlagWords[1] & proto::FlagsMetadataFlags2::PushTowardsClosestSpace) != 0;
    }

    std::array<uint64_t, 2> GameSession::OwnActorFlags() const {
        std::lock_guard lock(playerState.attrMutex);
        auto flags = playerState.ownFlagWords;
        if (!playerState.ownFlagWordsKnown[0])
            flags[0] |= proto::FlagsMetadataFlags1::AffectedByGravity;
        return flags;
    }

    int GameSession::GameType() const {
        const int mode = playerState.gameType.load();
        if (mode != 5)
            return mode;
        std::lock_guard<std::mutex> lk(worldState.settingsMutex);
        return worldState.settings.worldGameMode == 5 ? 0 : worldState.settings.worldGameMode;
    }

    bool GameSession::Spectator() const {
        const int mode = GameType();
        return mode == 6 || mode == 3 || mode == 4 || playerState.noClip;
    }

    bool GameSession::NoClip() const {
        return playerState.noClip || GameType() == 6;
    }

    float GameSession::FlySpeed() const {
        return playerState.flySpeed;
    }

    float GameSession::VFlySpeed() const {
        return playerState.vFlySpeed;
    }

    float GameSession::WalkSpeed() const {
        return playerState.walkSpeed;
    }

    uint64_t GameSession::CurrentServerTick() const {
        return motionState.serverTick;
    }

    bool GameSession::HaveStartPos() const {
        return loadProgress.haveStartPos;
    }

    void GameSession::GetStartPos(float out[3]) const {
        out[0] = loadProgress.startPos[0];
        out[1] = loadProgress.startPos[1];
        out[2] = loadProgress.startPos[2];
    }

    bool GameSession::HaveWorldSpawn() const {
        return worldState.haveWorldSpawn;
    }

    void GameSession::GetWorldSpawn(int out[3]) const {
        out[0] = worldState.spawn[0];
        out[1] = worldState.spawn[1];
        out[2] = worldState.spawn[2];
    }
}
