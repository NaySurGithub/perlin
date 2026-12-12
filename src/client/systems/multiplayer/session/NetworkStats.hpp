#pragma once

#include "network/LatencySamples.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perlin::session {
    struct NetworkStats {
        std::atomic<uint64_t> diagPackets{0};
        std::atomic<uint64_t> otherSubClientPackets{0};
        std::atomic<int64_t> lastPacketMs{0};
        std::string lastViolation;
        std::atomic<uint64_t> latencyRequests{0}, latencyReplies{0}, latencyReplyFailures{0};
        std::atomic<uint64_t> txPackets{0};
        std::atomic<uint64_t> txBytes{0};
        std::atomic<uint64_t> rxBytes{0};
        std::atomic<uint64_t> rxWireBytes{0};
        std::mutex idCountMutex;
        std::map<uint32_t, uint64_t> idCounts;
        std::atomic<uint32_t> diagLastId{0};
        std::chrono::steady_clock::time_point diagAt;
        uint64_t diagPrevPackets = 0;
        uint64_t diagPrevOtherSubClientPackets = 0;
        bool diagLostLogged = false;

        LatencySamples receiveLatency, codecLatency, dispatchLatency, transmitLatency;
        std::atomic<float> transportPingMs{-1.0f};
        std::chrono::steady_clock::time_point nextTransportSample{};
    };
}
