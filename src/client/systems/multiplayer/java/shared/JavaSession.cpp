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

    void GameSession::SelectJavaVersion(java::Version version) {
        // A session's protocol must not change after its connection has started.
        if (state != State::Disconnected || JavaTransport())
            return;
        if (auto selected = java::session::Create(version)) {
            StopChunkWorker();
            javaSession = std::move(selected);
        }
    }
    bool GameSession::ConnectJava(const std::string& host, uint16_t port) {
        if (Cancelled())
            return false;
        if (!javaPlay.authorize && !java::Loopback(host)) {
            FailConnect(
                "Select a verified Java Account before joining a remote Java server. Offline accounts are for local testing.");
            return false;
        }
        if (!javaSession)
            return false;
        const auto javaVersion = javaSession->Protocol();
        connectionState.serverAddress = host + ":" + std::to_string(port);
        connectionState.lastHost = host;
        connectionState.lastPort = port;
        const auto* profile = java::FindVersion(javaVersion);
        if (!profile) {
            FailConnect("Unsupported Java protocol");
            return false;
        }
        connectionState.gameVersion = std::string(profile->name);
        connectionState.serverProtocol = static_cast<int>(javaVersion);
        netLevel.SetJavaProtocol(static_cast<uint32_t>(javaVersion));
        loadProgress.grantedRadius = loadProgress.chunkRadius;
        ResetJavaConnection();
        blockPalette.SetSequential(false);
        state = State::Connecting;
        Log("java", "connecting to {} (protocol {})", connectionState.serverAddress,
            static_cast<int>(javaVersion));
        if (!javaSession->Open(host, port, playerName, javaPlay.authorize)) {
            FailConnect(JavaTransport()->Error().empty() ? "Invalid Java address or username"
                                                         : JavaTransport()->Error());
            return false;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!Cancelled() && state != State::InGame && state != State::Failed) {
            Update();
            if (std::chrono::steady_clock::now() > deadline) {
                FailConnect("Java world login timed out");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return !Cancelled() && state == State::InGame;
    }
    void GameSession::UpdateJava() {
        if (!JavaTransport() || state == State::Disconnected || state == State::Failed)
            return;
        JavaTransport()->Poll([this](uint32_t id, java::Reader& p) {
            return HandleJavaPacket(id, p);
        });
        if (JavaTransport()->GetState() == java::Connection::State::Play) {
            JavaInventoryPump();
            PumpJavaSkins();
        }
        const auto now = std::chrono::steady_clock::now();
        for (auto it = javaPlay.lightning.begin(); it != javaPlay.lightning.end();) {
            if (now >= it->second) {
                entities.RemoveRuntime(it->first);
                it = javaPlay.lightning.erase(it);
            } else
                ++it;
        }
        networkStats.txPackets = JavaTransport()->TxPackets();
        networkStats.txBytes = JavaTransport()->TxBytes();
        networkStats.rxBytes = JavaTransport()->RxBytes();
        networkStats.diagPackets = JavaTransport()->RxPackets();
        if (JavaTransport()->GetState() == java::Connection::State::Failed) {
            auto reason = Chat(JavaTransport()->Error());
            SetDisconnectInfo(-1, reason, true);
            FailConnect(reason);
            Log("java", "{}", reason);
        }
    }
}
