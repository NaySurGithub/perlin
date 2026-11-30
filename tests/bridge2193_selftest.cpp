#include "network/Stream.hpp"
#include "protocol/Packets.hpp"

#include <array>
#include <cstdio>
#include <utility>
#include <variant>
#include <vector>

namespace {
    using namespace perlin;

    int checks = 0, failures = 0;
    void Check(bool ok, const char* message) {
        ++checks;
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL bridge2193: %s\n", message);
        }
    }

    template <class P> bool Decode(const std::vector<uint8_t>& bytes, P& packet) {
        net::ReadStream stream(bytes.data(), bytes.size());
        return proto::Read(stream, packet) && stream.remaining() == 0;
    }
}

int main() {
    using namespace perlin;
    net::context::SetProtocol(2193);
    struct FlagsCase {
        uint64_t word;
        std::vector<uint8_t> bytes;
    };
    // Literal SetActorData payloads: actor 7, one FlagsExtended entry,
    // two empty property lists, tick 1. Values are signed-varint words.
    const std::array cases{
        FlagsCase{uint64_t{1}, {7, 1, 92, 7, 0, 2, 0, 0, 1}},
        FlagsCase{uint64_t{1} << 1, {7, 1, 92, 7, 0, 4, 0, 0, 1}},
        FlagsCase{uint64_t{1} << 12, {7, 1, 92, 7, 0, 0x80, 0x40, 0, 0, 1}},
        FlagsCase{uint64_t{1} << 45,
                  {7, 1, 92, 7, 0, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x10, 0, 0, 1}},
        FlagsCase{uint64_t{1} << 63,
                  {7, 1, 92, 7, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                   0xff, 1, 0, 0, 1}},
    };
    for (const auto& test : cases) {
        proto::SetEntityDataPacket packet;
        const bool decoded = Decode(test.bytes, packet);
        Check(decoded && packet.runtimeEntityId == 7 && packet.metadata.size() == 1,
              "literal extended flags decode through the 2193 facade");
        const int64_t* word = decoded && packet.metadata.size() == 1
                                  ? std::get_if<2>(&packet.metadata.front().value)
                                  : nullptr;
        Check(word && static_cast<uint64_t>(*word) == test.word,
              "laying down, sneezing, sleeping, escape and friction bits are not shifted or lost");
        proto::SetEntityDataPacket outgoing;
        outgoing.runtimeEntityId = 7;
        outgoing.tick = 1;
        proto::MetadataDictionaryEntry entry;
        entry.key = proto::MetadataDictionaryEntryKey::FlagsExtended;
        entry.type = proto::MetadataDictionaryEntryType::Long;
        entry.value.emplace<2>(static_cast<int64_t>(test.word));
        outgoing.metadata.push_back(entry);
        Check(net::Encode(outgoing) == test.bytes,
              "outgoing 2193 metadata preserves the literal extended bit word");
    }
    for (int64_t actorId : {int64_t{70}, int64_t{-70}}) {
        proto::ClientMovementPredictionSyncPacket packet;
        packet.entityUniqueId = actorId;
        // Zero flag word plus twelve zero float32 values precede ActorUniqueID.
        std::vector<uint8_t> expected(49, 0);
        expected.push_back(actorId > 0 ? 0x8c : 0x8b);
        expected.push_back(1);
        expected.push_back(0);
        Check(net::Encode(packet) == expected,
              "prediction sync serializes a signed unique ID in protocol 2193");
        proto::ClientMovementPredictionSyncPacket received;
        Check(Decode(expected, received) && received.entityUniqueId == actorId,
              "literal positive and negative prediction-sync IDs survive 2193 decoding");
    }
    const std::vector<uint8_t> fixedPeriod{2, 7, 1, 0x80, 1, 1, 'm', 0x0e, 0xc0, 0x5d, 0, 0};
    const std::vector<uint8_t> optionalPeriod{2, 7, 1, 0x80, 1, 1, 'm', 0x0e, 1, 0xc0, 0x5d, 0, 0};
    const std::array markerCases{
        std::pair{2168, fixedPeriod},
        std::pair{2193, fixedPeriod},
        std::pair{2225, optionalPeriod},
    };
    for (const auto& [protocol, bytes] : markerCases) {
        net::context::SetProtocol(protocol);
        proto::SyncWorldClocksPacket packet;
        Check(Decode(bytes, packet) && packet.addClockId == 7 && packet.addTimeMarkers.size() == 1 &&
                  packet.addTimeMarkers.front().id == 128 && packet.addTimeMarkers.front().period == 24000,
              "literal world-clock marker decodes with the period format of the negotiated profile");
        Check(net::Encode(packet) == bytes, "world-clock marker encodes the original period format");
    }
    const std::vector<uint8_t> oldOverride{0x8b, 1, 0x80, 1, 2, 0xf9, 0xff, 0xff, 0xff};
    const std::vector<uint8_t> taggedOverride{0x8b, 1, 0x80, 1, 2, 2, 0xf9, 0xff, 0xff, 0xff};
    const std::array overrideCases{
        std::pair{944, oldOverride}, std::pair{975, oldOverride}, std::pair{1001, oldOverride},
        std::pair{2168, taggedOverride}, std::pair{2193, taggedOverride}, std::pair{2225, taggedOverride},
    };
    for (const auto& [protocol, payload] : overrideCases) {
        net::context::SetProtocol(protocol);
        using Packet = proto::PlayerUpdateEntityOverridesPacket;
        Packet packet;
        Check(Decode(payload, packet) && packet.entityUniqueId == -70 && packet.propertyIndex == 128 &&
                  packet.type == proto::PlayerUpdateEntityOverridesPacketType::SetInt &&
                  std::get_if<int32_t>(&packet.value) && std::get<int32_t>(packet.value) == -7,
              "entity property override decodes a signed actor unique ID and fixed signed value");
        Check(net::Encode(packet) == payload, "entity property override preserves the original signed payload");
    }
    net::context::SetProtocol(2225);
    std::printf("bridge2193_selftest: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
