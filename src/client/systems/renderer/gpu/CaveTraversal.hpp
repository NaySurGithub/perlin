#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstddef>
#include <vector>
#include <algorithm>

namespace perlin::gpu {
    namespace cave {
        constexpr uint16_t kAll = 0x7fffu;
        constexpr std::array<std::array<uint16_t, 6>, 6> kConnections = [] {
            std::array<std::array<uint16_t, 6>, 6> result{};
            for (unsigned a = 0; a < 6; ++a)
                for (unsigned b = a + 1; b < 6; ++b)
                    result[a][b] = result[b][a] = uint16_t(1u << (a * (11 - a) / 2 + b - a - 1));
            return result;
        }();
        constexpr uint8_t ExitMask(uint16_t connectivity, unsigned entry) noexcept {
            if ((connectivity & kAll) == kAll) return uint8_t(63u ^ (1u << entry));
            if (!connectivity) return 0;
            uint8_t mask = 0;
            for (unsigned d = 0; d < 6; ++d)
                if (connectivity & kConnections[entry][d]) mask |= uint8_t(1u << d);
            return mask;
        }
        constexpr uint8_t OppositeMask(uint8_t dirs) noexcept {
            return uint8_t(((dirs & 0x15u) << 1) | ((dirs & 0x2au) >> 1));
        }
        // Bound the dense grid before allocating. Teleporting between distant
        // chunk sets may leave a very sparse extent; callers then conservatively
        // retain all sections instead of allocating a huge temporary grid.
        constexpr bool Fits(uint64_t w, uint64_t d, uint64_t h) noexcept {
            return w && d && h && w <= 65535 && d <= 65535 && h <= 32 &&
                   w * d <= 2000000 / h;
        }
        struct Move {
            uint16_t x, z;
            uint8_t s, entry, dirs;
        };
        static_assert(sizeof(Move) == 8);
        struct Scratch {
            std::vector<uint8_t> entered;
            std::vector<Move> moves;
        };
        // Same FIFO direction order and first-arrival path mask as the original
        // traversal. Mark each (cell, entry face) at enqueue time: a later path
        // to that entry would have been discarded at dequeue anyway.
        template<class Connectivity>
        void Traverse(int w, int d, int h, int sx, int sz, int ss, Connectivity connectivity,
                      Scratch& scratch, std::vector<uint32_t>& reached) {
            const size_t columns = size_t(w) * size_t(d);
            scratch.entered.assign(columns * size_t(h), 0);
            auto& moves = scratch.moves;
            moves.clear();
            reached.assign(columns, 0);
            constexpr int dx[6] = {0, 0, 0, 0, -1, 1};
            constexpr int dy[6] = {-1, 1, 0, 0, 0, 0};
            constexpr int dz[6] = {0, 0, -1, 1, 0, 0};
            const auto enqueue = [&](int x, int z, int s, unsigned dir, uint8_t dirs) {
                x += dx[dir]; z += dz[dir]; s += dy[dir];
                if (x < 0 || x >= w || z < 0 || z >= d || s < 0 || s >= h) return;
                const size_t col = size_t(z) * size_t(w) + size_t(x);
                const unsigned entry = dir ^ 1u;
                const uint8_t bit = uint8_t(1u << entry);
                uint8_t& done = scratch.entered[col * size_t(h) + size_t(s)];
                if (done & bit) return;
                done |= bit;
                reached[col] |= 1u << s;
                moves.push_back({uint16_t(x), uint16_t(z), uint8_t(s), uint8_t(entry), dirs});
            };
            reached[size_t(sz) * size_t(w) + size_t(sx)] |= 1u << ss;
            for (unsigned dir = 0; dir < 6; ++dir) enqueue(sx, sz, ss, dir, uint8_t(1u << dir));
            for (size_t head = 0; head < moves.size(); ++head) {
                const Move m = moves[head];
                unsigned exits = ExitMask(connectivity(m.x, m.z, m.s), m.entry) & ~OppositeMask(m.dirs);
                while (exits) {
                    const unsigned dir = std::countr_zero(exits);
                    exits &= exits - 1;
                    enqueue(m.x, m.z, m.s, dir, uint8_t(m.dirs | (1u << dir)));
                }
            }
        }
    }
}
