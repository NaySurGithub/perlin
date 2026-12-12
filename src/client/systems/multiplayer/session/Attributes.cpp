#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {

    bool GameSession::IsMovementAttribute(std::string_view name) {
        return name == "minecraft:movement" || name == "minecraft:underwater_movement" ||
               name == "minecraft:lava_movement" || name == "minecraft:air_drag_modifier";
    }

    std::vector<GameSession::AttributeUpdate> GameSession::TakeAttributeUpdates() {
        std::lock_guard lock(playerState.attrMutex);
        std::vector<AttributeUpdate> updates;
        updates.swap(playerState.pendingAttributeUpdates);
        return updates;
    }

    std::vector<GameSession::FreezeUpdate> GameSession::TakeFreezeUpdates() {
        std::lock_guard lock(playerState.attrMutex);
        std::vector<FreezeUpdate> updates;
        updates.swap(playerState.freezeUpdates);
        return updates;
    }

    void GameSession::ArmPredictionSync() {
        if (playerState.predictionSyncCountdown < 0)
            playerState.predictionSyncCountdown = 200;
    }

    void GameSession::NoteBrokenSupport(int x, int y, int z, std::vector<std::pair<int, uint16_t>> above) {
        std::lock_guard lock(blockChanges.supportMutex);
        blockChanges.brokenSupports.push_back({x, y, z, std::move(above), std::chrono::steady_clock::now()});
    }

    void GameSession::QueueInputFlag(uint32_t flag) {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.pendingInputFlags.push_back(flag);
    }

    std::vector<GameSession::ScriptMessage> GameSession::TakeScriptMessages() {
        std::lock_guard<std::mutex> lk(scriptMutex);
        return scriptMessages.Take();
    }

    float GameSession::TransportPingMs() const {
        return networkStats.transportPingMs.load(std::memory_order_relaxed);
    }

    uint64_t GameSession::PacketsSent() const {
        return networkStats.txPackets;
    }

    uint64_t GameSession::BytesSent() const {
        return networkStats.txBytes;
    }

    uint64_t GameSession::BytesReceived() const {
        return networkStats.ReceiveTotals().bytes;
    }

    std::vector<std::string> GameSession::ItemNameList() {
        std::lock_guard<std::mutex> lk(statusMutex);
        std::vector<std::string> out;
        out.reserve(inventoryState.itemNames.size());
        for (const auto& [id, name] : inventoryState.itemNames)
            out.push_back(name);
        return out;
    }

    uint64_t GameSession::PacketsReceived() const {
        return networkStats.ReceiveTotals().packets;
    }
}
