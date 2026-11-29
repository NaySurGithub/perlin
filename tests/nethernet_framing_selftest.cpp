#include "network/NetherNetFraming.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

using namespace perlin::nethernet;

static void Check(bool pass, const char* message) {
    if (!pass) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int main() {
    Reassembler receiver;
    const std::vector<uint8_t> packet{1, 2, 3, 4, 5};
    std::vector<std::vector<uint8_t>> frames;
    const auto collect = [&](std::span<const uint8_t> frame) {
        frames.emplace_back(frame.begin(), frame.end());
        return true;
    };

    Check(SendFramed(packet, 3, true, collect), "reliable packet should fragment");
    Check(frames == std::vector<std::vector<uint8_t>>{{2, 1, 2}, {1, 3, 4}, {0, 5}},
          "fragments must fit the negotiated limit and count down to zero");
    Check(!receiver.Receive(frames[0], true), "partial reliable packet must stay buffered");
    Check(!receiver.Receive(frames[1], true), "intermediate fragment must stay buffered");
    Check(receiver.Receive(std::array<uint8_t, 2>{0, 9}, false) == std::vector<uint8_t>{9},
          "unreliable delivery must leave reliable reassembly intact");
    Check(receiver.Receive(frames[2], true) == packet, "reliable packet must round trip");
    Check(!receiver.Receive(frames[0], false), "unreliable channel must reject fragments");

    frames.clear();
    Check(!SendFramed(packet, 3, false, collect) && frames.empty(),
          "oversized unreliable packet must send nothing");
    Check(!SendFramed(packet, 1, true, collect) && frames.empty(),
          "non-empty packet needs room beyond the header");
    Check(SendFramed({}, 1, true, collect) && frames == std::vector<std::vector<uint8_t>>{{0}},
          "an empty payload still has a countdown header");
    Check(receiver.Receive(frames.front(), true) == std::vector<uint8_t>{},
          "a header-only frame carries an empty packet");

    frames.clear();
    const std::vector<uint8_t> maxCount(kMaxFragments, 99);
    Check(SendFramed(maxCount, 2, true, collect) && frames.size() == kMaxFragments &&
              frames.front().front() == 254 && frames.back().front() == 0,
          "255 fragments must fit in one packet");
    for (size_t i = 0; i + 1 < frames.size(); ++i)
        Check(!receiver.Receive(frames[i], true), "255-frame packet must wait for its last frame");
    Check(receiver.Receive(frames.back(), true) == maxCount, "255-frame packet must round trip");

    frames.clear();
    Check(!SendFramed(std::vector<uint8_t>(256), 2, true, collect) && frames.empty(),
          "256 fragments must be refused before sending anything");
    Check(SendFramed(std::vector<uint8_t>(kFragmentSize + 1), kFragmentSize * 2, true, collect) &&
              frames.size() == 2 && frames[0].size() == kFragmentSize + 1,
          "keep the local payload cap when the peer accepts larger SCTP messages");

    Check(!receiver.Receive(std::array<uint8_t, 2>{2, 1}, true), "start partial packet");
    Check(!receiver.Receive(std::array<uint8_t, 2>{0, 3}, true), "a skipped count must discard partial data");
    Check(receiver.Receive(std::array<uint8_t, 2>{0, 4}, true) == std::vector<uint8_t>{4},
          "the next packet must start clean");
    Check(!receiver.Receive(std::array<uint8_t, 2>{255, 1}, true), "receiver must reject 256 fragments");

    size_t calls = 0;
    Check(!SendFramed(packet, 3, true, [&](auto) { return ++calls < 2; }) && calls == 2,
          "send must stop when the channel rejects a frame");
}
