#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace perlin::session {

    enum class BatchCompression : uint8_t { Zlib = 0x00, Snappy = 0x01, None = 0xFF };

    BatchCompression SelectBatchCompression(uint16_t algorithm, uint16_t threshold, size_t size);

    struct LoginProtocolSelection {
        enum class Source { Transport, Override, Advertisement, Transfer, CurrentRetry };
        int protocol = 0;
        Source source = Source::Transport;
    };

    LoginProtocolSelection SelectLoginProtocol(int transportProtocol, int advertisedProtocol,
                                                int previousProtocol, bool transfer,
                                                int overrideProtocol = 0, bool retryCurrent = false);

    bool IsInformativeAdvertisement(int protocol, std::string_view version);
    bool ShouldRetryTransferProtocol(int attemptedProtocol, int overrideProtocol,
                                     bool raknet, bool explicitClientRejection);

    enum class PlayStatusKind { LoginSuccess, FailedClient, FailedSpawn, PlayerSpawn, Other };

    enum class Phase { WaitingPlayStatus, InGame, Other };

    enum class OutdatedSide { None, Client, Server };

    struct PlayStatusDecision {
        enum class Action { Ignore, Fail, SendCacheStatus, EnterGame };

        Action action = Action::Ignore;
        std::string error;
        OutdatedSide outdated = OutdatedSide::None;
    };

    PlayStatusDecision DecidePlayStatus(PlayStatusKind status, int statusCode, Phase phase,
                                        bool cacheStatusSent);

    // A PlayerSpawn status begins a loading cycle even when the connection
    // already entered the game. Coalesce repeats while its acknowledgement is pending.
    constexpr bool BeginsSpawnCycle(bool spawnSeen, bool initialized) {
        return !spawnSeen || initialized;
    }

    constexpr int RequestedStreamingRadius(int requested, bool localLoopback, bool initialized) {
        return localLoopback && !initialized ? std::min(requested, 2) : requested;
    }

    template <class ColumnReady>
    bool TerrainFootprintReady(double x, double z, double padding, ColumnReady&& ready) {
        constexpr double blockLimit = std::numeric_limits<int>::max();
        if (!(std::abs(x) + padding <= blockLimit && std::abs(z) + padding <= blockLimit))
            return false;
        const auto chunk = [](double position) { return static_cast<int>(std::floor(position / 16.0)); };
        const int minX = chunk(x - padding), maxX = chunk(x + padding);
        const int minZ = chunk(z - padding), maxZ = chunk(z + padding);
        for (int cx = minX; cx <= maxX; ++cx)
            for (int cz = minZ; cz <= maxZ; ++cz)
                if (!ready(cx, cz))
                    return false;
        return true;
    }

    std::string DescribeDisconnect(int reason, const std::string& message);

}
