#include "network/Stream.hpp"
#include "protocol/Packets.hpp"

#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

int main() {
    using namespace perlin;
    const net::context::ScopedSettings context({2225, -1});
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            std::fprintf(stderr, "FAIL item-stack response: %s\n", message);
        return condition;
    };
    bool passed = true;
    struct NameCase {
        std::vector<uint8_t> wire;
        std::optional<std::string> name;
    };
    const std::array cases{
        NameCase{{0}, std::nullopt},
        NameCase{{1, 0}, ""},
        NameCase{{1, 3, 'N', 'e', 'w'}, "New"},
    };
    for (const auto& test : cases) {
        std::vector<uint8_t> bytes{
            2,                // Two responses.
            0, 5, 1, 1,       // Success, request -3, one present container.
            12, 0, 1,         // Combined inventory, no dynamic ID, one slot.
            7, 7, 1, 1, 14,   // Requested and actual slot 7, count 1, stack ID 7.
            3, 'O', 'l', 'd', // Unredacted custom name.
        };
        bytes.insert(bytes.end(), test.wire.begin(), test.wire.end());
        bytes.insert(bytes.end(), {
            13,      // Durability correction -7.
            1, 9, 0, // Error, request -5, no containers.
        });

        proto::ItemStackResponsePacket packet;
        net::ReadStream stream(bytes.data(), bytes.size());
        const bool decoded = check(proto::Read(stream, packet) && stream.remaining() == 0,
                                   "literal response decodes completely");
        passed &= decoded;
        if (!decoded)
            continue;
        const bool hasSlot = check(packet.responses.size() == 2 && packet.responses[0].containers &&
                                       packet.responses[0].containers->size() == 1 &&
                                       packet.responses[0].containers->front().slots.size() == 1,
                                   "both responses and the changed slot survive");
        passed &= hasSlot;
        if (!hasSlot)
            continue;
        const auto& first = packet.responses[0].containers->front().slots.front();
        passed &= check(first.customName == "Old" && first.filteredCustomName == test.name,
                        "preserve absent, present empty and present nonempty filtered names");
        passed &= check(first.durabilityCorrection == -7 && packet.responses[1].requestId == -5,
                        "the filtered name leaves the following fields aligned");
        passed &= check(net::Encode(packet) == bytes, "encode to the original wire bytes");
    }
    return passed ? 0 : 1;
}
