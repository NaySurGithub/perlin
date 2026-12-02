#include "client/systems/renderer/gpu/TerrainRecordArena.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>
#include <unordered_map>
#include <vector>

int main() {
    using perlin::gpu::TerrainRecordArena;
    TerrainRecordArena arena;
    const auto a = arena.Allocate(10), b = arena.Allocate(20), c = arena.Allocate(30);
    if (a != 0 || b != 10 || c != 30) return 1;
    arena.Free(a, 10); arena.Free(b, 20);
    if (arena.FreeCount() != 30 || arena.Allocate(24) != 0 || arena.FreeCount() != 6) return 2;
    arena.Free(c, 30);
    if (arena.HighWater() != 24 || arena.FreeCount() != 0) return 3;
    arena.Free(0, 24);
    if (arena.HighWater() != 0) return 4;
    // A steady resident world, but continuously changing section counts as
    // chunks stream in and out. Verify no overlaps or lost/free record slots.
    struct Entry { uint32_t start, oldStart, size; };
    std::vector<Entry> entries;
    std::unordered_map<uint32_t, std::vector<uint32_t>> oldFree;
    uint32_t oldEnd = 0;
    uint64_t live = 0;
    std::vector<uint8_t> occupied;
    std::mt19937 rng(8675309);
    const auto alloc = [&] {
        const uint32_t n = 1 + rng() % 48;
        const uint32_t start = arena.Allocate(n);
        auto& holes = oldFree[n];
        uint32_t oldStart;
        if (holes.empty()) { oldStart = oldEnd; oldEnd += n; }
        else { oldStart = holes.back(); holes.pop_back(); }
        occupied.resize(std::max<size_t>(occupied.size(), arena.HighWater()));
        for (uint32_t i = start; i < start + n; ++i) {
            if (occupied[i] != 0) return false;
            occupied[i] = 1;
        }
        entries.push_back({start, oldStart, n}); live += n;
        return true;
    };
    for (int i = 0; i < 512; ++i) if (!alloc()) return 5;
    uint64_t oldScan = 0, newScan = 0;
    for (int i = 0; i < 100000; ++i) {
        const size_t at = rng() % entries.size();
        const auto e = entries[at];
        entries[at] = entries.back(); entries.pop_back();
        arena.Free(e.start, e.size); oldFree[e.size].push_back(e.oldStart); live -= e.size;
        for (uint32_t j = e.start; j < e.start + e.size; ++j) {
            if (!occupied[j]) return 6;
            occupied[j] = 0;
        }
        if (!alloc()) return 7;
        if (live + arena.FreeCount() != arena.HighWater()) return 8;
        oldScan += oldEnd; newScan += arena.HighWater();
        if (i % 128 == 0) {
            if (std::count(occupied.begin(), occupied.end(), uint8_t{1}) != static_cast<ptrdiff_t>(live)) return 9;
            if (std::any_of(occupied.begin() + arena.HighWater(), occupied.end(), [](uint8_t x){return x != 0;})) return 10;
        }
    }
    std::printf("100000 mixed-size updates: old high water %u, coalescing %u; cumulative scan slots %llu -> %llu\n", oldEnd, arena.HighWater(), static_cast<unsigned long long>(oldScan), static_cast<unsigned long long>(newScan));
    for (const auto& e : entries) arena.Free(e.start, e.size);
    if (arena.HighWater() || arena.FreeCount()) return 11;
    arena.Reset();
    return 0;
}
