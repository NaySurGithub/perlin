#pragma once
#include "client/systems/replay/ReplayFormat.hpp"
#include <deque>
#include <limits>
#include <optional>
#include <utility>

namespace perlin::replay {
    // Opt-in rolling replay building block. The caller supplies a complete,
    // independently playable checkpoint at a packet boundary. No disk I/O,
    // encoder, thread, or background copy runs unless the caller uses it.
    class MomentBuffer {
    public:
        MomentBuffer(size_t byteLimit, uint32_t durationMs)
            : limit(byteLimit), window(durationMs) {}
        size_t Bytes() const { return bytes; }
        size_t Checkpoints() const { return segments.size(); }
        void Clear() { segments.clear(); bytes = 0; }
        Pose StartPose() const { return segments.empty() ? Pose{} : segments.front().pose; }
        uint32_t DurationMs() const { return segments.empty() ? 0 : lastTime - segments.front().time; }
        bool Checkpoint(uint32_t time, std::vector<Record> snapshot, Pose pose = {}) {
            if (snapshot.empty() || (!segments.empty() && time < lastTime)) return false;
            size_t cost = sizeof(Segment);
            if (cost > limit) return false;
            // Charge allocated packet storage, not only the transmitted bytes.
            if (snapshot.capacity() > (limit > cost ? (limit-cost)/sizeof(Record) : 0)) return false;
            cost += snapshot.capacity() * sizeof(Record);
            for (auto& r : snapshot) {
                if (r.dir != Dir::ToClient || r.body.capacity() > limit - cost) return false;
                cost += r.body.capacity();
                r.timeMs = 0;
            }
            if (cost > limit) return false;
            while (!segments.empty() && cost > limit - bytes) DropOldest();
            segments.push_back({time, cost, std::move(snapshot), {}, pose});
            bytes += cost;
            lastTime = time;
            Trim(time);
            return !segments.empty();
        }
        bool Push(Dir dir, uint32_t id, uint32_t time, const std::vector<uint8_t>& body) {
            if (segments.empty() || time < lastTime || dir == Dir::Snapshot) return false;
            const size_t overhead = sizeof(Record) + 2 * sizeof(void*);
            if (limit < overhead || body.size() > limit-overhead) { Clear(); return false; }
            const size_t cost = overhead + body.size();
            while (segments.size() > 1 && cost > limit - bytes) DropOldest();
            if (cost > limit - bytes) { Clear(); return false; }
            auto& s = segments.back();
            s.packets.push_back({dir, time, id, body});
            s.cost += cost; bytes += cost; lastTime = time;
            Trim(time);
            return !segments.empty();
        }
        // Extract is intentionally separate from capture (and should be called
        // on a worker in production). A clip never starts without a checkpoint.
        std::optional<std::vector<Record>> Clip() const {
            if (segments.empty()) return std::nullopt;
            std::vector<Record> result = segments.front().snapshot;
            const uint32_t start = segments.front().time;
            for (const auto& s : segments) for (const auto& packet : s.packets) {
                result.push_back(packet);
                result.back().timeMs -= start;
            }
            return result;
        }
    private:
        struct Segment {
            uint32_t time;
            size_t cost;
            std::vector<Record> snapshot;
            std::deque<Record> packets;
            Pose pose;
        };
        void DropOldest() { bytes -= segments.front().cost; segments.pop_front(); }
        void Trim(uint32_t time) {
            // Retain the last checkpoint before the requested window.
            while (segments.size() > 1 && time - segments[1].time >= window) DropOldest();
            // A stalled checkpoint generator must not keep an unbounded history.
            if (!segments.empty() && time - segments.front().time > uint64_t(window) * 2) Clear();
        }
        std::deque<Segment> segments;
        size_t limit, bytes = 0;
        uint32_t window, lastTime = 0;
    };
}
