#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    void GameSession::CancelConnect() noexcept {
        cancelled.store(true, std::memory_order_release);
    }

    bool GameSession::Cancelled() const noexcept {
        return cancelled.load(std::memory_order_acquire);
    }

    void GameSession::SetPackDirectory(const std::string& dir) {
        packs.SetDirectory(dir);
    }

    std::vector<PackDownloader::PackFile> GameSession::ServerPackFiles() const {
        return packs.Files();
    }

    bool GameSession::Transferring() const {
        return transferring;
    }

    bool GameSession::FlatWorld() const {
        return flatWorld;
    }

    uint64_t GameSession::WorldSerial() const {
        return worldSerial.load(std::memory_order_acquire);
    }

    bool GameSession::Hardcore() const {
        return hardcore;
    }

    GameSession::PlayerPose GameSession::GetPose() const {
        return pose;
    }

    uint64_t GameSession::GetRuntimeId() const {
        return runtimeId;
    }

    void GameSession::EndBlockActionTick() {
        std::lock_guard lock(pendingInputMutex);
        blockActionGroup++;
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
        return serverUi.formClosed.exchange(false);
    }

    GameSession::ScoreboardView GameSession::Scoreboard() const {
        return *ScoreboardSnapshot();
    }

    uint32_t GameSession::InputLocks() const {
        return inputLocks.load();
    }

    bool GameSession::IsImmobile() const {
        return immobile.load();
    }

    uint32_t GameSession::HiddenHud() const {
        return hiddenHud.load();
    }

    std::optional<std::array<float, 3>> GameSession::OwnSeatOffset() const {
        std::lock_guard lock(attrMutex);
        return ownSeatOffset;
    }

    std::string GameSession::OwnNameTag() const {
        std::lock_guard lock(attrMutex);
        return ownNameTag;
    }

    bool GameSession::RidingAsDriver() const {
        return ridingDriver.load();
    }

    int GameSession::JavaPassengerIndex() const {
        return javaPassengerIndex.load();
    }

    int GameSession::JavaPassengerCount() const {
        return javaPassengerCount.load();
    }

    void GameSession::SetPredictedVehicle(uint64_t runtime) {
        predictedVehicleRuntime = runtime;
    }

    uint64_t GameSession::LastAuthTick() const {
        return authTick;
    }

    uint64_t GameSession::CorrectionCount() const {
        return correctionsReceived.load();
    }

    GameSession::CommandResult GameSession::LastCommandResult() const {
        std::lock_guard lock(commandResultMutex);
        return commandResult;
    }
}
