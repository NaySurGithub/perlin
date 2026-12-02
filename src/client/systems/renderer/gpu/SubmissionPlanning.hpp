#pragma once
#include <conduit/submission.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <limits>
#include <vector>

namespace perlin::gpu::submission {
    inline uint64_t Digest(std::span<const uint8_t> bytes) {
        uint64_t h = 14695981039346656037ull;
        for (uint8_t b : bytes) h = (h ^ b) * 1099511628211ull;
        return h;
    }

    // Ranges are sorted by beginning, and end is monotonic. The batch builder
    // may overlap by alignment padding; choose the last applicable beginning.
    template<class Batch>
    size_t FindStagingBatch(std::span<const Batch> batches, uint64_t source) {
        const auto it = std::upper_bound(batches.begin(), batches.end(), source,
            [](uint64_t value, const Batch& b) { return value < b.begin; });
        if (it == batches.begin()) return batches.size();
        const auto prev = it - 1;
        return source < prev->end ? static_cast<size_t>(prev - batches.begin()) : batches.size();
    }

    struct WorkRange { size_t first = 0, end = 0; };
    // Groups cover contiguous nonempty copy ranges. Balance the number of
    // copies per recording job without ever splitting a destination group.
    // Bound the number of command lists by the supplied worker budget.
    template<class Group>
    size_t PartitionGroups(std::span<const Group> groups, std::span<WorkRange> jobs) {
        const size_t count = std::min(groups.size(), jobs.size());
        if (!count) return 0;
        size_t first = 0;
        for (size_t lane = 0; lane < count; ++lane) {
            const size_t left = count - lane;
            const size_t maxEnd = groups.size() - (left - 1);
            const size_t remaining = groups.back().end - groups[first].first;
            const size_t target = groups[first].first + remaining / left + (remaining % left != 0);
            size_t end = first + 1;
            if (left == 1) end = maxEnd;
            else while (end < maxEnd && groups[end - 1].end < target) {
                // If the next whole group crosses the target, choose the
                // closer boundary. Always leave one group per remaining lane.
                if (groups[end].end >= target && target - groups[end - 1].end <= groups[end].end - target)
                    break;
                ++end;
            }
            jobs[lane] = {first, end};
            first = end;
        }
        return count;
    }

    struct CopyRange {
        conduit::buffer_handle dst, src;
        uint64_t dstOffset = 0, srcOffset = 0, bytes = 0;
    };
    constexpr bool MergeCopy(CopyRange& a, const CopyRange& b) {
        if (!a.bytes || !b.bytes || a.dst != b.dst || a.src != b.src ||
            a.bytes > UINT64_MAX - a.dstOffset || a.bytes > UINT64_MAX - a.srcOffset ||
            a.dstOffset + a.bytes != b.dstOffset || a.srcOffset + a.bytes != b.srcOffset ||
            b.bytes > UINT64_MAX - a.bytes || b.bytes > UINT64_MAX - b.dstOffset ||
            b.bytes > UINT64_MAX - b.srcOffset) return false;
        a.bytes += b.bytes;
        return true;
    }
    constexpr uint32_t DrawBound(uint32_t need, uint32_t capacity) { return std::min(need, capacity); }
    constexpr bool CountFits(uint32_t need, uint32_t capacity, uint32_t limit) {
        return need <= capacity && need <= limit;
    }

    // Changes are compared against the last staged copy, not the working mirror:
    // freed/reused slots may be changed before their next visibility upload.
    template<class T, class Fn>
    void DirtySpans(std::span<const T> current, std::span<const T> previous, size_t maxGap, Fn emit) {
        size_t i = 0;
        while (i < current.size()) {
            if (i < previous.size() && current[i] == previous[i]) { ++i; continue; }
            const size_t first = i++;
            size_t last = i;
            while (i < current.size()) {
                if (i >= previous.size() || current[i] != previous[i]) last = i + 1;
                else if (i - last >= maxGap) break;
                ++i;
            }
            emit(first, last - first);
        }
    }
}
