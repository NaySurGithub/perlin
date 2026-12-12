#include "client/systems/multiplayer/GameSession.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <utility>

namespace perlin {

    bool bedrock::Session::Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable) {
        auto& observers = game.observers;
        auto& stats = game.networkStats;

        if (game.IsJava() || packetId > wire::PacketHeader::kIdMask)
            return false;
        // Every caller binds the settings for these bytes. Keep that snapshot
        // through taps and logging even if a reconnect changes the session.
        if (observers.sentTapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(observers.tapMutex);
            if (observers.sentTap)
                observers.sentTap(packetId, body);
        }
        if (observers.replayMode)
            return true;
        packetlog::Record(true, packetId, body.data(), body.size());
        if ((packetId == 144 || packetId == 36 || packetId == 44 || packetId == 31) &&
            observers.tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(observers.tapMutex);
            if (observers.recordTap)
                observers.recordTap(1, packetId, body);
        }
        if (observers.dropOutActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(observers.dropMutex);
            if (std::ranges::find(observers.droppedOut, packetId) != observers.droppedOut.end())
                return true;
        }
        const auto started = NetworkClock::now();
        std::lock_guard<std::mutex> txLock(txMutex);
        const auto result = SendLocked(packetId, body, reliable);
        if (result == bedrock::Session::SendResult::CipherError) {
            game.state = GameSession::State::Failed;
            return false;
        }
        const bool sent = result == bedrock::Session::SendResult::Sent;
        if (sent) {
            stats.txPackets++;
            stats.txBytes += body.size();
        }
        stats.transmitLatency.Add(
            std::chrono::duration<double, std::milli>(NetworkClock::now() - started).count());
        return sent;
    }

    void bedrock::Session::StartBatchPipeline() {
        if (!game.observers.replayMode && StartReceive())
            Log("net", "ordered asynchronous receive codec enabled");
        else
            batchPipelineAttempted = true;
    }

    void bedrock::Session::StopBatchPipeline() {
        StopReceive();
        game.networkStats.transportPingMs = -1.0f;
    }

    void bedrock::Session::HandleBatch(PreparedBatch batch) {
        auto& stats = game.networkStats;

        if (game.Cancelled())
            return;
        const auto dispatchStarted = NetworkClock::now();
        if (batch.received != NetworkClock::time_point{})
            stats.receiveLatency.Add(
                std::chrono::duration<double, std::milli>(dispatchStarted - batch.received).count());
        if (batch.decoding != NetworkClock::time_point{} && batch.ready >= batch.decoding)
            stats.codecLatency.Add(
                std::chrono::duration<double, std::milli>(batch.ready - batch.decoding).count());
        struct DispatchTimer {
            LatencySamples& samples;
            NetworkClock::time_point start;
            ~DispatchTimer() {
                samples.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - start).count());
            }
        } timer{stats.dispatchLatency, dispatchStarted};
        if (!batch.error.empty()) {
            game.lastError = std::move(batch.error);
            game.state = GameSession::State::Failed;
            return;
        }
        stats.rxWireBytes += batch.wireBytes;
        if (batch.bytes.size() == batch.offset)
            return;
        wire::Reader r(batch.bytes.data() + batch.offset, batch.bytes.size() - batch.offset);
        for (;;) {
            wire::FramedPacket packet;
            const auto result = wire::ReadFramedPacket(r, packet);
            if (result == wire::PacketReadResult::End)
                return;
            if (result != wire::PacketReadResult::Packet) {
                game.lastError = result == wire::PacketReadResult::TruncatedBatch ? "truncated batch"
                                                                                  : "truncated packet header";
                game.state = GameSession::State::Failed;
                return;
            }
            if (!packet.header.ForPrimaryClient()) {
                ++stats.otherSubClientPackets;
                continue;
            }
            const std::vector<uint8_t> body(packet.body.begin(), packet.body.end());
            if (game.Cancelled())
                return;
            game.OnGamePacket(packet.header.id, body);
            if (game.Cancelled() || game.state == GameSession::State::Failed)
                return;
        }
    }
}
