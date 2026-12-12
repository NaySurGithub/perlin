#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    const std::string& GameSession::PlayerName() const {
        return playerName;
    }

    std::string GameSession::WorldName() const {
        std::lock_guard lock(worldNameMutex);
        return worldName;
    }

    void GameSession::SetPlayerName(const std::string& name) {
        playerName = name.empty() ? std::string("Perlin") : name;
    }

    void GameSession::SetNetherNetSignaling(SignalingRoute route) {
        signalingRoute = route;
    }

    void GameSession::FailConnect(std::string error) {
        lastError = std::move(error);
        state = State::Failed;
    }

    void GameSession::SetInjectedTransport(std::unique_ptr<Transport> transport) {
        bedrockSession.injectedTransport = std::move(transport);
    }

    void GameSession::SetFriendLease(std::shared_ptr<friendworld::Lease> lease) {
        friendLease = std::move(lease);
    }

    void GameSession::SetSkin(LoadedSkin loaded) {
        skin = std::move(loaded);
    }

    const LoadedSkin& GameSession::Skin() const {
        return skin;
    }

    entity::EntityTracker& GameSession::Entities() {
        return entities;
    }

    void GameSession::SetAccount(std::shared_ptr<xbox::Account> a, std::string loginKey) {
        account = std::move(a);
        accountKey = std::move(loginKey);
    }

    void GameSession::SetEmbeddedAccountCacheKey(std::string loginKey) {
        SetAccount(nullptr, std::move(loginKey));
    }

    void GameSession::SetJoinOlderServers(bool on) {
        joinOlderServers = on;
    }

    void GameSession::SetChunkRadius(int r) {
        chunkRadius =
            platform::kAndroidArm32 ? std::clamp(r, 2, platform::kAndroidArm32MaxRenderDistance) : r;
    }

    int GameSession::RequestedRadius() const {
        return chunkRadius;
    }

    void GameSession::SetProtocolOverride(int protocol, std::string version) {
        protocolOverride = protocol;
        versionOverride = std::move(version);
    }

    void GameSession::RequestChunkRadiusNow() {
        SendRequestChunkRadius();
    }

    void GameSession::SetNearRadius(int r) {
        chunkPipeline.nearRadius = r;
    }

    int GameSession::NearRadius() const {
        return chunkPipeline.nearRadius;
    }

    void GameSession::SetMaxViewDistance(int r) {
        maxViewDistance = r;
    }

    int GameSession::GrantedRadius() const {
        return grantedRadius.load();
    }
}
