#include "client/systems/multiplayer/GameSession.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/bedrock/ClientIdentity.hpp"

namespace perlin {
    GameSession::GameSession() : GameSession(BlockPalette::Instance()) {}

    GameSession::GameSession(BlockPalette& palette) : blockPalette(palette) {
        bedrock::Handlers::Bind(*this);
        chunkPipeline.Start();
    }
    GameSession::~GameSession() {
        Retire();
    }

    const session::LocalPlayerState& GameSession::Player() const {
        return playerState;
    }

    const session::WorldState& GameSession::World() const {
        return worldState;
    }

    const session::ServerUiState& GameSession::ServerUi() const {
        return serverUi;
    }

    const session::MovementState& GameSession::Movement() const {
        return motionState;
    }

    const session::LoadingProgress& GameSession::Loading() const {
        return loadProgress;
    }

    session::PlayerActions& GameSession::Actions() {
        if (IsJava())
            return javaPlayer;
        return interactions;
    }

    const char* GameSession::PacketName(uint32_t id) {
        return proto::PacketName(id);
    }

    bool GameSession::Connect(const std::string& host, uint16_t port) {
        if (IsJava())
            return javaPlay.Connect(host, port);
        return bedrockSession.ConnectWithRetry(host, port, false);
    }

    void GameSession::SetDisconnectInfo(int reason, const std::string& message, bool lost) {
        std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
        if (connectionState.disconnectInfo.happened && !lost)
            return;
        connectionState.disconnectInfo.happened = true;
        connectionState.disconnectInfo.reason = reason;
        connectionState.disconnectInfo.message = message;
        connectionState.disconnectInfo.connectionLost = lost;
    }

    void GameSession::Retire() {
        CancelConnect();
        Disconnect();
        if (connectionState.authTask.valid())
            connectionState.authTask.wait();
        chunkPipeline.Stop();
    }

    void GameSession::Disconnect() {
        connectionState.transferRequested = false;
        if (connectionState.transferThread.joinable() && !bedrockSession.IsTransferWorker())
            connectionState.transferThread.join();
        state = State::Disconnected;
        if (javaPlay.Transport())
            javaPlay.Transport()->Close();
        bedrockSession.StopBatchPipeline();
        bedrockSession.Disconnect();
        {
            std::lock_guard<std::mutex> lk(scriptMutex);
            scriptMessages.Clear();
        }
        entities.ClearServerAnimations();
        bedrockSession.ResetNegotiation();
        SetEmbeddedPaused(false);
    }

    bool GameSession::CanUpdate() const {
        return !Cancelled() && (!connectionState.transferring.load(std::memory_order_acquire) ||
                                bedrockSession.IsTransferWorker());
    }

    void GameSession::Update() {
        if (!CanUpdate())
            return;
        std::lock_guard lock(connectionState.updateMutex);
        if (!CanUpdate())
            return;
        if (IsJava()) {
            javaPlay.Update();
            return;
        }
        if (connectionState.transferRequested && !connectionState.transferring &&
            !bedrockSession.IsTransferWorker()) {
            bedrockSession.BeginTransfer();
            return;
        }
        bedrockSession.Update();
    }

    bool GameSession::IsJava1122() const {
        return javaSession && javaSession->Protocol() == java::Version::Release1122;
    }

    bool GameSession::IsJava() const {
        return static_cast<bool>(javaSession);
    }

    void GameSession::SelectJavaVersion(java::Version version) {
        // A session's protocol must not change after its connection has started.
        if (state != State::Disconnected || javaPlay.Transport())
            return;
        if (auto selected = java::session::Create(version)) {
            chunkPipeline.Stop();
            javaSession = std::move(selected);
        }
    }
}
