#pragma once

#include "network/NetherNetFraming.hpp"

#include <atomic>
#include <concurrentqueue.h>
#include <mutex>

namespace perlin::nethernet {
    struct ChannelInbox {
        std::atomic<bool> open{false};
        std::atomic<bool> failed{false};
        moodycamel::ConcurrentQueue<std::vector<uint8_t>> packets;

        bool IsOpen() const { return open && !failed; }

        void Receive(std::span<const uint8_t> frame, bool reliable) {
            std::lock_guard lock(mutex);
            if (!failed)
                if (auto packet = reassembly.Receive(frame, reliable))
                    packets.enqueue(std::move(*packet));
        }

    private:
        std::mutex mutex;
        Reassembler reassembly;
    };
}
