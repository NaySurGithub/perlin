#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace perlin::gpu {
    struct QuadSpan {
        uint32_t first = 0, end = 0;
        uint32_t Count() const { return end - first; }
        explicit operator bool() const { return first < end; }
        void Include(QuadSpan other) {
            if (!other) return;
            if (!*this) { *this = other; return; }
            first = std::min(first, other.first);
            end = std::max(end, other.end);
        }
    };

    using QuadSortKey = std::pair<float, uint32_t>;

    // Input keys retain the current draw order as their tie breaker. A
    // permutation cannot move an element across an unchanged prefix/suffix.
    inline QuadSpan SortQuadKeys(std::span<QuadSortKey> keys) {
        bool sorted = true;
        for (size_t i = 1; i < keys.size() && sorted; ++i)
            sorted = keys[i - 1].first >= keys[i].first;
        if (sorted) return {};
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
            return a.first > b.first || (a.first == b.first && a.second < b.second);
        });
        uint32_t first = 0, end = static_cast<uint32_t>(keys.size());
        while (first < end && keys[first].second == first) ++first;
        while (end > first && keys[end - 1].second == end - 1) --end;
        return {first, end};
    }

    // Only the changed span needs scratch space. Unchanged interior entries
    // are left in place; source entries are read from the snapshot.
    template<class T>
    void PermuteQuadSpan(T* base, size_t elementsPerQuad, std::span<const QuadSortKey> keys,
                         QuadSpan span, std::vector<T>& scratch) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (!span) return;
        T* first = base + size_t{span.first} * elementsPerQuad;
        scratch.assign(first, base + size_t{span.end} * elementsPerQuad);
        for (uint32_t i = span.first; i < span.end; ++i) {
            const uint32_t from = keys[i].second;
            if (from == i) continue;
            std::memcpy(base + size_t{i} * elementsPerQuad,
                        scratch.data() + size_t{from - span.first} * elementsPerQuad,
                        elementsPerQuad * sizeof(T));
        }
    }
}
