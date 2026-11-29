#pragma once
#include "client/ui/draw/Canvas.hpp"
#include <algorithm>
#include <cstring>

namespace perlin::ui::draw {
    template<class Release>
    void ReleaseMeshes(std::vector<Batch>& batches, Release release) {
        for (auto& batch : batches) {
            if (batch.mesh) release(batch.mesh);
            batch.mesh = 0;
        }
    }

    // A mesh owns geometry, not texture/scissor/layer state. Move ownership only
    // when the vertex and index buffers are byte-for-byte identical.
    template<class Release>
    void ReconcileMeshes(std::vector<Batch>& previous, std::vector<Batch>& next, Release release) {
        for (size_t i = 0; i < std::min(previous.size(), next.size()); ++i) {
            auto& a = previous[i]; auto& b = next[i];
            if (a.mesh && a.indices == b.indices && a.vertices.size() == b.vertices.size() &&
                (a.vertices.empty() || std::memcmp(a.vertices.data(), b.vertices.data(),
                                                  a.vertices.size() * sizeof(UiVertex)) == 0)) {
                b.mesh = a.mesh;
                a.mesh = 0;
            }
        }
        ReleaseMeshes(previous, release);
    }
}
