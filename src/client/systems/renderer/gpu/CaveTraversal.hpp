#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    // A path cannot reverse on any axis. All arrivals at a cell therefore
    // have the same forbidden directions, determined by its offset from the
    // camera. Visit columns from the inside out and merge arrivals before
    // reading connectivity. Each horizontal face holds one bit per section.
    class CaveTraversal {
        struct Faces {
            uint32_t west, east, north, south;
        };
        static constexpr uint16_t ConnectionBit(int a, int b) {
            if (a == b)
                return 0;
            if (a > b)
                std::swap(a, b);
            return static_cast<uint16_t>(1u << (a * (11 - a) / 2 + b - a - 1));
        }
        static uint32_t Exits(uint16_t conn, int entry) {
            uint32_t mask = 0;
            for (int d = 0; d < 6; ++d)
                if (conn & ConnectionBit(entry, d))
                    mask |= 1u << d;
            return mask;
        }
        std::vector<Faces> faces;
        std::vector<uint32_t> reached;

        template <class Visit> static void Outward(int center, int count, Visit visit) {
            visit(center);
            for (int i = center - 1; i >= 0; --i)
                visit(i);
            for (int i = center + 1; i < count; ++i)
                visit(i);
        }

    public:
        // Coordinates are local to the grid. A missing section is open, as
        // before; callers supply its 15-bit connectivity in that case.
        template <class Connectivity>
        std::span<const uint32_t> Walk(int w, int d, int h, int sx, int sz, int ss,
                                       Connectivity&& connectivity) {
            const size_t columns = size_t(w) * d;
            faces.resize(columns);
            reached.resize(columns);
            const auto column = [w](int x, int z) {
                return size_t(z) * w + x;
            };
            Outward(sz, d, [&](int z) {
                Outward(sx, w, [&](int x) {
                    const size_t col = column(x, z);
                    const uint32_t fromX = x < sx ? faces[col + 1].west : x > sx ? faces[col - 1].east : 0;
                    const uint32_t fromZ = z < sz ? faces[col + w].north : z > sz ? faces[col - w].south : 0;
                    const bool origin = x == sx && z == sz;
                    uint32_t hit = fromX | fromZ;
                    Faces out{};
                    uint32_t open = 0;
                    if (hit || origin) {
                        const auto step = [&](int s, bool fromY) -> uint32_t {
                            const uint32_t bit = 1u << s;
                            const bool seed = origin && s == ss;
                            if (!fromY && !(hit & bit) && !seed)
                                return 0;
                            hit |= bit;
                            const uint16_t conn = seed ? 0x7fff : connectivity(col, s) & 0x7fff;
                            if (conn == 0x7fff) {
                                open |= bit;
                                return 63;
                            }
                            if (!conn)
                                return 0;
                            uint32_t exits = 0;
                            if (fromX & bit)
                                exits |= Exits(conn, x < sx ? 5 : 4);
                            if (fromZ & bit)
                                exits |= Exits(conn, z < sz ? 3 : 2);
                            if (fromY)
                                exits |= Exits(conn, s < ss ? 1 : 0);
                            if (exits & 16)
                                out.west |= bit;
                            if (exits & 32)
                                out.east |= bit;
                            if (exits & 4)
                                out.north |= bit;
                            if (exits & 8)
                                out.south |= bit;
                            return exits;
                        };
                        const uint32_t center = step(ss, false);
                        uint32_t down = center, up = center;
                        for (int s = ss - 1; s >= 0; --s)
                            down = step(s, down & 1);
                        for (int s = ss + 1; s < h; ++s)
                            up = step(s, up & 2);
                    }
                    faces[col] = {out.west | open, out.east | open, out.north | open, out.south | open};
                    reached[col] = hit;
                });
            });
            for (int z = std::max(0, sz - 1); z <= std::min(d - 1, sz + 1); ++z)
                for (int x = std::max(0, sx - 1); x <= std::min(w - 1, sx + 1); ++x)
                    for (int s = std::max(0, ss - 1); s <= std::min(h - 1, ss + 1); ++s)
                        reached[column(x, z)] |= 1u << s;
            return reached;
        }
        size_t ScratchBytes() const noexcept {
            return faces.capacity() * sizeof(Faces) + reached.capacity() * sizeof(uint32_t);
        }
    };
}
