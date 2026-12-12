#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {

    void GameSession::ClearDeath() {
        std::lock_guard<std::mutex> lk(playerState.deathMutex);
        playerState.deathPending = false;
    }

    GameSession::ScreenAnimation GameSession::TakeScreenAnimation() {
        std::lock_guard<std::mutex> lk(worldState.settingsMutex);
        return std::exchange(worldState.screenAnimation, ScreenAnimation{});
    }

    bool GameSession::TakeCreditsRequest() {
        return worldState.creditsRequested.exchange(false);
    }

    int GameSession::OwnPermission() const {
        std::lock_guard<std::mutex> lk(serverUi.tabMutex);
        const auto it = serverUi.permByUid.find(motionState.uniqueId);
        return it == serverUi.permByUid.end() ? -1 : it->second;
    }

    void GameSession::SetPacketHandler(PacketHandler h) {
        observers.onPacket = std::move(h);
    }

    void GameSession::SetDroppedPackets(std::vector<uint32_t> ids) {
        std::lock_guard<std::mutex> lk(observers.dropMutex);
        observers.dropped.assign(ids.begin(), ids.end());
        observers.dropActive.store(!observers.dropped.empty(), std::memory_order_release);
    }

    std::vector<std::pair<uint32_t, uint32_t>> GameSession::PacketCounts() {
        const auto counts = networkStats.PacketCounts();
        std::vector<std::pair<uint32_t, uint32_t>> out;
        out.reserve(counts.size());
        for (const auto& [id, count] : counts)
            out.emplace_back(id, static_cast<uint32_t>(count));
        return out;
    }

    bool GameSession::SendRaw(uint32_t id, const std::vector<uint8_t>& body) {
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        return bedrockSession.Transmit(id, body, true);
    }

    void GameSession::SetDroppedOutgoing(std::vector<uint32_t> ids) {
        std::lock_guard<std::mutex> lk(observers.dropMutex);
        observers.droppedOut.assign(ids.begin(), ids.end());
        observers.dropOutActive.store(!observers.droppedOut.empty(), std::memory_order_release);
    }

    void GameSession::SetRecordTap(RecordTap t) {
        std::lock_guard<std::mutex> lk(observers.tapMutex);
        observers.recordTap = std::move(t);
        observers.tapActive.store(static_cast<bool>(observers.recordTap), std::memory_order_release);
    }
}
