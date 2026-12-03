#pragma once

#include "util/VarInt.hpp"

#include <cstdint>
#include <span>

namespace perlin::proto {
    // Bedrock's game packet header is one unsigned VarInt. Keep routing
    // metadata intact until the receiving session has validated it.
    struct PacketHeader {
        static constexpr uint32_t kIdMask = 0x3ffu;
        static constexpr uint32_t kHeaderMask = 0x3fffu;
        uint32_t id = 0;
        uint8_t senderSubClientId = 0;
        uint8_t targetSubClientId = 0;
        uint32_t reserved = 0;

        static constexpr PacketHeader Decode(uint32_t raw) {
            return {raw & kIdMask, static_cast<uint8_t>((raw >> 10) & 3u),
                    static_cast<uint8_t>((raw >> 12) & 3u), raw & ~kHeaderMask};
        }

        // Perlin currently implements one local player (sub-client zero).
        // Server packets for other local players do not belong to this session.
        constexpr bool ForPrimaryClient() const {
            return senderSubClientId == 0 && targetSubClientId == 0;
        }
    };

    struct FramedPacket {
        PacketHeader header;
        std::span<const uint8_t> body;
    };

    enum class PacketReadResult { Packet, End, TruncatedBatch, TruncatedHeader };

    // Consume exactly one length-delimited packet, including its full header.
    // Return a borrowed body so routing can be checked before copying or decoding.
    inline PacketReadResult ReadFramedPacket(wire::Reader& batch, FramedPacket& out) {
        if (batch.Remaining() == 0)
            return PacketReadResult::End;
        uint32_t size = 0;
        if (!batch.ReadVarUint32(size) || batch.Remaining() < size)
            return PacketReadResult::TruncatedBatch;
        wire::Reader packet(batch.Cursor(), size);
        uint32_t raw = 0;
        if (!packet.ReadVarUint32(raw))
            return PacketReadResult::TruncatedHeader;
        out = {PacketHeader::Decode(raw), {packet.Cursor(), packet.Remaining()}};
        batch.Skip(size);
        return PacketReadResult::Packet;
    }
}
