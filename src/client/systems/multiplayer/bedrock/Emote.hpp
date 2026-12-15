#pragma once

#include "client/systems/model/Emote.hpp"
#include "protocol/Packets.hpp"

namespace perlin::bedrock {
    inline proto::EmotePacket WavePacket(uint64_t runtimeId) {
        proto::EmotePacket packet;
        packet.entityId = runtimeId;
        packet.emoteId = emotes::kWave.packetId;
        packet.emoteLengthTicks = emotes::kWave.ticks;
        packet.flags = proto::EmotePacketFlags::MuteChat;
        return packet;
    }

    // Servers may rewrite flags and duration. Never interpret a packet as animation data.
    inline emotes::Id RemoteEmote(const proto::EmotePacket& packet, uint64_t self) {
        if (!self || !packet.entityId || packet.entityId == self)
            return emotes::Id::None;
        return packet.emoteId == emotes::kWave.packetId ? emotes::Id::Wave : emotes::Id::None;
    }
}
