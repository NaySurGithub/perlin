#include "client/systems/multiplayer/GameSession.hpp"
#include <algorithm>
#include <mutex>

namespace perlin {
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

}
