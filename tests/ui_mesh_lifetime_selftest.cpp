#include "client/ui/draw/MeshLifetime.hpp"
#include <iostream>
#include <unordered_set>
#include <cstdlib>
using namespace perlin;
using namespace perlin::ui::draw;
int main() {
    std::unordered_set<uint32_t> alive;
    uint32_t id = 0;
    size_t created = 0;
    auto release = [&](uint32_t h) {
        if (alive.erase(h) != 1)
            std::abort();
    };
    auto upload = [&](std::vector<Batch>& b) {
        for (auto& x : b)
            if (!x.mesh) {
                x.mesh = ++id;
                alive.insert(id);
                ++created;
            }
    };
    std::vector<Batch> current;
    for (int tick = 0; tick < 10000; ++tick) {
        std::vector<Batch> next(31);
        for (size_t i = 0; i < next.size(); ++i) {
            next[i].vertices.push_back({float(i), 0, 0, 0xffffffff, 0, 0});
            next[i].indices = {0};
        }
        next[0].vertices[0].x = float(tick); // only one mesh actually changes
        ReconcileMeshes(current, next, release);
        upload(next);
        current = std::move(next);
        if (alive.size() != 31)
            return 1;
    }
    if (created != 10030)
        return 2;
    ReleaseMeshes(current, release);
    if (!alive.empty())
        return 3;
    // Adding/removing a first batch used to reupload every shifted mesh.
    size_t shiftedStart = created;
    current.resize(100);
    for (size_t i = 0; i < current.size(); ++i) {
        current[i].vertices.push_back({float(i), 0, 0, 0xffffffff, 0, 0});
        current[i].indices = {0};
    }
    upload(current);
    std::vector<Batch> moved(101);
    moved[0].vertices.push_back({-1, 0, 0, 0xffffffff, 0, 0});
    moved[0].indices = {0};
    for (size_t i = 0; i < current.size(); ++i) {
        moved[i + 1].vertices = current[i].vertices;
        moved[i + 1].indices = current[i].indices;
    }
    ReconcileMeshes(current, moved, release);
    upload(moved);
    if (created - shiftedStart != 101 || alive.size() != 101)
        return 4;
    std::vector<Batch> removed(100);
    for (size_t i = 0; i < removed.size(); ++i) {
        removed[i].vertices = moved[i + 1].vertices;
        removed[i].indices = moved[i + 1].indices;
    }
    ReconcileMeshes(moved, removed, release);
    upload(removed);
    if (created - shiftedStart != 101 || alive.size() != 100)
        return 5;
    ReleaseMeshes(removed, release);
    if (!alive.empty())
        return 6;
    std::cout << "100 shifted batches: only one new mesh uploaded; removal reused all 100 meshes\n";
    created = shiftedStart;
    std::cout << "10,000 scene replacements: max 31 active meshes, 0 after close, " << created
              << " uploads (vs 310,000)\n";
}
