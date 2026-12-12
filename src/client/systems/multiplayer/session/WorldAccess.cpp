#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    void GameSession::CancelConnect() noexcept {
        connectionState.cancelled.store(true, std::memory_order_release);
    }

    bool GameSession::Cancelled() const noexcept {
        return connectionState.cancelled.load(std::memory_order_acquire);
    }

    void GameSession::SetPackDirectory(const std::string& dir) {
        bedrockSession.packs.SetDirectory(dir);
    }

    std::vector<PackDownloader::PackFile> GameSession::ServerPackFiles() const {
        return bedrockSession.packs.Files();
    }

    bool GameSession::Transferring() const {
        return connectionState.transferring;
    }

    void GameSession::EndBlockActionTick() {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.blockActionGroup++;
    }

    bool GameSession::TakeBlockNamesLearned() {
        return blockNamesLearned.exchange(false);
    }

    bool GameSession::ServerAuthoritativeBlockBreaking() const {
        return serverAuthBreaking.load();
    }

    std::string GameSession::ServerBrand() const {
        std::lock_guard lock(brandMutex);
        return serverBrand;
    }

    bool GameSession::TakeFormClosed() {
        std::lock_guard lock(serverUi.mutex);
        return std::exchange(serverUi.formClosed, false);
    }

    GameSession::ScoreboardView GameSession::Scoreboard() const {
        return *ScoreboardSnapshot();
    }

    std::optional<std::array<float, 3>> GameSession::OwnSeatOffset() const {
        std::lock_guard lock(playerState.attrMutex);
        return motionState.ownSeatOffset;
    }

    int java::PlayerActions::PassengerIndex() const {
        return game.motionState.javaPassengerIndex.load();
    }

    int java::PlayerActions::PassengerCount() const {
        return game.motionState.javaPassengerCount.load();
    }

    void GameSession::SetPredictedVehicle(uint64_t runtime) {
        motionState.predictedVehicleRuntime = runtime;
    }

}
