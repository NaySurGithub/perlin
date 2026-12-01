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
