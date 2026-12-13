#pragma once

#include "world/level/Level.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/renderer/SoftwareRayVolume.hpp"
#include "world/level/lighting/LightRegistry.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/blocks/BlockCollision.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

namespace perlin::worldview {
    // A bounded, camera-centred snapshot of loaded block geometry. Never wait
    // for missing chunks, and never hold the world lock during material lookup.
    class SoftwareRayScene {
    public:
        SoftwareRayScene(BlockPalette& palette, LightRegistry& lights) : palette(palette), lights(lights) {}

        void Reset() {
            if (!valid)
                return;
            valid = false;
            owner = nullptr;
            std::vector<uint16_t>().swap(raw);
            std::vector<rayvolume::Cell>().swap(pixels);
            std::vector<rayvolume::Cell>().swap(materials);
        }

        template <class Renderer>
        void Update(Renderer& renderer, const Level& level, const BlockLibrary& blocks, double x, double y,
                    double z) {
            using namespace rayvolume;
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::abs(x) > 1000000.0 ||
                std::abs(z) > 1000000.0 || std::abs(y) > 1000000000.0) {
                Reset();
                return;
            }
            const auto aligned = [](double v) {
                return static_cast<int>(std::floor(v / 16.0)) * 16 - 32;
            };
            const std::array<int, 3> next{
                aligned(x), std::clamp(aligned(y), Chunk::MIN_Y, Chunk::MIN_Y + Chunk::HEIGHT - kSide),
                aligned(z)};
            const uint64_t clear = level.clearCounter.load(std::memory_order_acquire);
            const uint64_t change = level.changeCounter.load(std::memory_order_acquire);
            const uint64_t material = blocks.CacheIdentity();
            const uint64_t light = lights.Generation();
            const auto now = std::chrono::steady_clock::now();
            const bool replace = !valid || owner != &level || clear != lastClear ||
                                 material != lastMaterial || light != lastLight || next != origin;
            if (replace || (change != lastChange && now - lastRefresh >= std::chrono::milliseconds(250))) {
                origin = next;
                raw.resize(kCells);
                pixels.resize(kPixels);
                const Cell unknown = Encode(CellKind::Unknown);
                std::array<bool, 16> dirty{};
                std::array<bool, 64> present{};
                // Read versions and snapshot only changed columns. Unknown
                // sections are kept unknown even if a column was unloaded.
                {
                    std::lock_guard lock(level.mutex);
                    for (int cz = 0; cz < 4; ++cz) {
                        for (int cx = 0; cx < 4; ++cx) {
                            const size_t col = cz * 4 + cx;
                            const auto it = level.chunks.find({origin[0] / 16 + cx, origin[2] / 16 + cz});
                            const bool ready =
                                it != level.chunks.end() && !it->second.streaming && !it->second.lodOnly;
                            const Stamp stamp{ready ? it->second.version : 0,
                                              ready ? it->second.incarnation : 0, ready};
                            dirty[col] = replace || stamp != stamps[col];
                            stamps[col] = stamp;
                            if (!dirty[col] || !ready)
                                continue;
                            const auto& chunk = it->second;
                            for (int sy = 0; sy < 4; ++sy) {
                                const int baseY = origin[1] + sy * 16;
                                present[(sy * 4 + cz) * 4 + cx] = true;
                                for (int dy = 0; dy < 16; ++dy)
                                    chunk.CopyRows(baseY + dy, 0, 16, 0, 16,
                                                   raw.data() + Index(cx * 16, sy * 16 + dy, cz * 16), kSide);
                            }
                        }
                    }
                    lastChange = level.changeCounter.load(std::memory_order_relaxed);
                }
                if (materials.empty() || material != lastMaterial || light != lastLight)
                    materials.assign(65536, Cell{0, 0, 0, 1});
                bool changed = false;
                for (int cz = 0; cz < 4; ++cz)
                    for (int cx = 0; cx < 4; ++cx) {
                        if (!dirty[cz * 4 + cx])
                            continue;
                        changed = true;
                        for (int sy = 0; sy < 4; ++sy) {
                            const bool loaded = present[(sy * 4 + cz) * 4 + cx];
                            for (int dy = 0; dy < 16; ++dy)
                                for (int dz = 0; dz < 16; ++dz) {
                                    const size_t row = Index(cx * 16, sy * 16 + dy, cz * 16 + dz);
                                    if (!loaded) {
                                        std::fill_n(pixels.data() + row, 16, unknown);
                                        continue;
                                    }
                                    for (size_t dx = 0; dx < 16; ++dx) {
                                        const uint16_t id = raw[row + dx];
                                        Cell& cached = materials[id];
                                        if (cached[3] == 1)
                                            cached = Classify(id, blocks, pixels.data() + MaterialIndex(id));
                                        pixels[row + dx] = cached;
                                    }
                                }
                        }
                        MarkEmptyBricks(pixels.data(), cx * 16, cz * 16);
                    }
                if (changed)
                    ++revision;
                valid = true;
                owner = &level;
                lastClear = clear;
                lastMaterial = material;
                lastLight = light;
                lastRefresh = now;
            }
            static_assert(sizeof(Cell) == 4);
            renderer.SetRayVolume(origin, revision,
                                  {reinterpret_cast<const uint8_t*>(pixels.data()), kBytes});
        }

    private:
        BlockPalette& palette;
        LightRegistry& lights;

        rayvolume::Cell Classify(uint16_t id, const BlockLibrary& blocks, rayvolume::Cell* material) {
            using namespace rayvolume;
            if (!id)
                return Encode(CellKind::Empty);
            const auto name = palette.Name(id);
            if (name == "minecraft:air" || name == "minecraft:cave_air" || name == "minecraft:void_air")
                return Encode(CellKind::Empty);
            // A reflected ray can originate in a water cell. Water is
            // transmissive for this opaque-geometry visibility approximation.
            if (name == "minecraft:water" || name == "minecraft:flowing_water")
                return Encode(CellKind::Transmissive);
            const auto& app = blocks.Look(id);
            const auto props = lights.Resolve(id);
            if (app.side < 0 || app.side >= 8192 || app.cutout)
                return Encode(CellKind::Unknown);
            const auto tile = [&](int value) -> unsigned {
                return static_cast<unsigned>(value >= 0 && value < 8192 ? value : app.side);
            };
            const auto byte = [](float v) -> uint8_t {
                return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            const auto t = tile(app.top), s = tile(app.side), b = tile(app.bottom);
            material[0] = {static_cast<uint8_t>(t), static_cast<uint8_t>(t >> 8), static_cast<uint8_t>(s),
                           static_cast<uint8_t>(s >> 8)};
            material[1] = {static_cast<uint8_t>(b), static_cast<uint8_t>(b >> 8), byte(app.tintR),
                           byte(app.tintG)};
            material[2] = {byte(app.tintB),
                           static_cast<uint8_t>((app.tintTop ? 1 : 0) | (app.tintSide ? 2 : 0) |
                                                (app.tintBottom ? 4 : 0)),
                           0, 0};
            bool full = app.shape == BlockAppearance::Shape::Cube && props.opacity == 15;
            if (full)
                if (const auto* mask = lights.Occlusion(id))
                    for (int face = 0; face < 6; ++face)
                        full = full && mask->Full(face);
            // Only explicitly named, axis-aligned half slabs are represented
            // by collision geometry. Do not invent full cubes for stairs,
            // foliage, glass or custom geometry; let raster effects handle them.
            if (name.starts_with("minecraft:") && name.ends_with("_slab")) {
                const auto& shape = LevelCollision::ShapeOf(id);
                if (shape.boxes.size() == 1 && !shape.randomOffset && !shape.fluid) {
                    const auto& b = shape.boxes.front();
                    if (b.x0 == 0 && b.z0 == 0 && b.x1 == 1 && b.z1 == 1) {
                        if (b.y0 == 0 && b.y1 == 0.5)
                            return Encode(CellKind::LowerSlab, id, props.emission);
                        if (b.y0 == 0.5 && b.y1 == 1)
                            return Encode(CellKind::UpperSlab, id, props.emission);
                        full = full && b.y0 == 0 && b.y1 == 1;
                    } else
                        full = false;
                } else
                    full = false;
            }
            if (full)
                return Encode(CellKind::Solid, id, props.emission);
            return Encode(CellKind::Unknown);
        }
        struct Stamp {
            uint64_t version = 0, incarnation = 0;
            bool ready = false;
            bool operator==(const Stamp&) const = default;
        };
        std::array<Stamp, 16> stamps{};
        bool valid = false;
        const Level* owner = nullptr;
        uint64_t lastClear = 0, lastChange = 0, lastMaterial = 0, lastLight = 0, revision = 0;
        std::array<int, 3> origin{};
        std::chrono::steady_clock::time_point lastRefresh{};
        std::vector<uint16_t> raw;
        std::vector<rayvolume::Cell> pixels;
        std::vector<rayvolume::Cell> materials;
    };
}
