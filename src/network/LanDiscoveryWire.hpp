#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace perlin::lan {
    struct Host;

    namespace wire {
        constexpr size_t kMaxDatagramSize = 65507;
        constexpr uint64_t kReliableVersion = 1;
        enum Kind : uint16_t { Request = 0, Response = 1, Message = 2, ReliableMessage = 3, Ack = 4 };

        struct Packet {
            Kind kind = Request;
            uint64_t sender = 0;
            uint64_t version = 0;
            uint64_t recipient = 0;
            uint64_t stream = 0;
            uint64_t sequence = 0;
            std::string text;
            std::vector<uint8_t> advertisement;
        };

        std::vector<uint8_t> Encode(const Packet& packet);
        bool Decode(std::span<const uint8_t> datagram, Packet& packet);
        bool ParseServerData(const std::vector<uint8_t>& body, Host& host);
    }
}
