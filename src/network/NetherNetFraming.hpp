#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace perlin::nethernet {
    inline constexpr size_t kFragmentSize = 262143;
    inline constexpr uint8_t kMaxFragments = 255;

    inline size_t FrameMessageLimit(size_t messageLimit) {
        return std::min(messageLimit, kFragmentSize + 1);
    }

    template <class Send>
    bool SendFramed(std::span<const uint8_t> packet, size_t messageLimit, bool reliable, Send&& send) {
        if (packet.empty()) {
            const uint8_t header = 0;
            return messageLimit > 0 && send(std::span<const uint8_t>(&header, 1));
        }
        if (messageLimit <= 1)
            return false;

        const size_t payloadLimit = FrameMessageLimit(messageLimit) - 1;
        const size_t count = (packet.size() - 1) / payloadLimit + 1;
        if (count > (reliable ? kMaxFragments : 1))
            return false;

        std::vector<uint8_t> frame(std::min(payloadLimit, packet.size()) + 1);
        for (size_t remaining = count; remaining > 0; --remaining) {
            const auto payload = packet.first(std::min(payloadLimit, packet.size()));
            frame.resize(payload.size() + 1);
            frame[0] = static_cast<uint8_t>(remaining - 1);
            std::ranges::copy(payload, frame.begin() + 1);
            if (!send(std::span<const uint8_t>(frame)))
                return false;
            packet = packet.subspan(payload.size());
        }
        return true;
    }

    class Reassembler {
    public:
        std::optional<std::vector<uint8_t>> Receive(std::span<const uint8_t> frame, bool reliable) {
            if (!reliable) {
                if (frame.empty() || frame.size() > kFragmentSize + 1 || frame.front() != 0)
                    return std::nullopt;
                return std::vector<uint8_t>(frame.begin() + 1, frame.end());
            }

            if (frame.empty() || frame.size() > kFragmentSize + 1 || frame.front() == kMaxFragments ||
                (expected && frame.front() != *expected)) {
                packet.clear();
                expected.reset();
                return std::nullopt;
            }

            packet.insert(packet.end(), frame.begin() + 1, frame.end());
            if (frame.front() == 0) {
                expected.reset();
                return std::exchange(packet, {});
            }
            expected = static_cast<uint8_t>(frame.front() - 1);
            return std::nullopt;
        }

    private:
        std::vector<uint8_t> packet;
        std::optional<uint8_t> expected;
    };
}
