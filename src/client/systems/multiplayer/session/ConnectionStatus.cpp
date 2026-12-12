#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    void session::LoadingProgress::ResetSpawn() {
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
    }

    void GameSession::SetSentTap(SentTap t) {
        std::lock_guard<std::mutex> lk(observers.tapMutex);
        observers.sentTap = std::move(t);
        observers.sentTapActive.store(static_cast<bool>(observers.sentTap), std::memory_order_release);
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
        return bedrockSession.packs.GetProgress();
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

    bool GameSession::TakeChargedItemUseReset() {
        return playerState.chargedItemUseReset.exchange(false);
    }

    bool GameSession::TakeServerStoppedUsingItem() {
        return playerState.serverStoppedUsingItem.exchange(false);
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

}
