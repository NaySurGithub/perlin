#pragma once
#include <cassert>
#include <cstdint>
#include <map>
#include <iterator>
#include <set>
#include <utility>

namespace perlin::gpu {
    // Stable record indices: best-fit holes, merge neighbors on free and
    // immediately trim unused tail records. Never relocate a live record.
    class TerrainRecordArena {
    public:
        uint32_t Allocate(uint32_t size) {
            assert(size != 0);
            auto fit = sizes.lower_bound({size, 0});
            if (fit == sizes.end()) {
                const auto start = end;
                end += size;
                return start;
            }
            const auto [available, start] = *fit;
            Erase(ranges.find(start));
            if (available > size) Insert(start + size, available - size);
            return start;
        }
        void Free(uint32_t start, uint32_t size) {
            assert(size && start <= end && size <= end - start);
            auto next = ranges.lower_bound(start);
            if (next != ranges.begin()) {
                auto prev = std::prev(next);
                assert(prev->first + prev->second <= start);
                if (prev->first + prev->second == start) {
                    start = prev->first;
                    size += prev->second;
                    Erase(prev);
                }
            }
            assert(next == ranges.end() || start + size <= next->first);
            if (next != ranges.end() && start + size == next->first) {
                size += next->second;
                Erase(next);
            }
            if (start + size == end) end = start;
            else Insert(start, size);
        }
        uint32_t HighWater() const { return end; }
        uint32_t FreeCount() const { return holes; }
        void Reset() { end = holes = 0; ranges.clear(); sizes.clear(); }
    private:
        using Ranges = std::map<uint32_t, uint32_t>;
        void Insert(uint32_t start, uint32_t size) {
            ranges.emplace(start, size);
            sizes.emplace(size, start);
            holes += size;
        }
        void Erase(Ranges::iterator it) {
            holes -= it->second;
            sizes.erase({it->second, it->first});
            ranges.erase(it);
        }
        Ranges ranges;
        std::set<std::pair<uint32_t, uint32_t>> sizes;
        uint32_t end = 0, holes = 0;
    };
}
