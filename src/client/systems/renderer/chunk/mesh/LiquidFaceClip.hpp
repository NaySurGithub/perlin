#pragma once
#include <array>
#include <cstdint>
#include <cmath>

namespace perlin::mesh_detail::liquidclip {
    using Mask = uint8_t;
    constexpr bool Occupied(Mask mask, int x, int y, int z) {
        return (mask & (1u << (x + 2 * y + 4 * z))) != 0;
    }
    constexpr Mask Slab(bool top) { return top ? 0xcc : 0x33; }
    constexpr Mask Stair(int direction, bool top, int corner) {
        Mask result = 0;
        for (int x = 0; x < 2; ++x)
            for (int z = 0; z < 2; ++z) {
                int lx = x, lz = z;
                switch (direction & 3) {
                case 1: lx = 1 - x; lz = 1 - z; break;
                case 2: lx = z; lz = 1 - x; break;
                case 3: lx = 1 - z; lz = x; break;
                }
                const bool extra = corner == 1 ? lx == 1 || lz == 0
                                 : corner == 2 ? lx == 1 || lz == 1
                                 : corner == 3 ? lx == 1 && lz == 0
                                 : corner == 4 ? lx == 1 && lz == 1 : lx == 1;
                result |= static_cast<Mask>(1u << (x + 2 * int(top) + 4 * z));
                if (extra)
                    result |= static_cast<Mask>(1u << (x + 2 * int(!top) + 4 * z));
            }
        return result;
    }

    struct Vertex {
        std::array<float, 3> position{};
        std::array<float, 2> uv{};
    };
    struct Polygon {
        // A triangle clipped to an axis-aligned box has at most nine vertices.
        std::array<Vertex, 12> v{};
        int count = 0;
    };
    inline Polygon Clip(const Polygon& in, int axis, float limit, bool keepGreater) {
        Polygon out;
        if (in.count == 0)
            return out;
        const auto distance = [&](const Vertex& vertex) {
            return (vertex.position[axis] - limit) * (keepGreater ? 1.0f : -1.0f);
        };
        auto previous = in.v[in.count - 1];
        float dp = distance(previous);
        for (int i = 0; i < in.count; ++i) {
            const auto& current = in.v[i];
            const float dc = distance(current);
            if (dp != 0.0f && dc != 0.0f && (dp >= 0.0f) != (dc >= 0.0f)) {
                const float t = dp / (dp - dc);
                Vertex v;
                for (int j = 0; j < 3; ++j)
                    v.position[j] = previous.position[j] + t * (current.position[j] - previous.position[j]);
                v.position[axis] = limit;
                for (int j = 0; j < 2; ++j)
                    v.uv[j] = previous.uv[j] + t * (current.uv[j] - previous.uv[j]);
                out.v[out.count++] = v;
            }
            if (dc >= 0.0f)
                out.v[out.count++] = current;
            previous = current;
            dp = dc;
        }
        return out;
    }
    inline bool HasArea(const Vertex& a, const Vertex& b, const Vertex& c) {
        const float x = b.position[0] - a.position[0], y = b.position[1] - a.position[1],
                    z = b.position[2] - a.position[2];
        const float u = c.position[0] - a.position[0], v = c.position[1] - a.position[1],
                    w = c.position[2] - a.position[2];
        const float nx = y * w - z * v, ny = z * u - x * w, nz = x * v - y * u;
        return nx * nx + ny * ny + nz * nz > 1e-14f;
    }
    struct Bounds {
        std::array<float, 3> lo{0, 0, 0}, hi{1, 1, 1};
        bool visible = true;
    };
    // Four half-cell rectangles cover a boundary face. Water and solid faces
    // must never occupy the same rectangle. The top retains the original
    // fluid slope, clipping against solid steps rather than flattening it.
    constexpr Bounds FaceBounds(Mask own, Mask adjacent, int nx, int ny, int nz, int a, int b) {
        Bounds out;
        if (ny != 0) {
            out.lo[0] = a * 0.5f; out.hi[0] = (a + 1) * 0.5f;
            out.lo[2] = b * 0.5f; out.hi[2] = (b + 1) * 0.5f;
            if (ny > 0) {
                out.visible = !Occupied(own, a, 1, b);
                // The horizontal stair tread occupies y=0.5, not the fluid.
                if (Occupied(own, a, 0, b))
                    out.lo[1] = 0.5001f;
                if (Occupied(adjacent, a, 0, b))
                    out.hi[1] = 0.9999f;
            } else {
                out.visible = !Occupied(own, a, 0, b) && !Occupied(adjacent, a, 1, b);
            }
        } else if (nx != 0) {
            out.lo[2] = a * 0.5f; out.hi[2] = (a + 1) * 0.5f;
            out.lo[1] = b * 0.5f; out.hi[1] = (b + 1) * 0.5f;
            const int edge = nx > 0 ? 1 : 0;
            out.visible = !Occupied(own, edge, b, a) && !Occupied(adjacent, 1 - edge, b, a);
        } else if (nz != 0) {
            out.lo[0] = a * 0.5f; out.hi[0] = (a + 1) * 0.5f;
            out.lo[1] = b * 0.5f; out.hi[1] = (b + 1) * 0.5f;
            const int edge = nz > 0 ? 1 : 0;
            out.visible = !Occupied(own, a, b, edge) && !Occupied(adjacent, a, b, 1 - edge);
        }
        return out;
    }
}
