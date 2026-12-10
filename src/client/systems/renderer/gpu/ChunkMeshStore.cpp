#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/ChunkMeshStore.hpp"
#include "util/Env.hpp"
#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/TerrainGather.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/ArenaEvacuation.hpp"
#include "client/systems/renderer/gpu/ArenaMaintenancePolicy.hpp"
#include "client/systems/gfx/QuadIndices.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace perlin::gpu {
    namespace {
        constexpr uint64_t kBlockBytes = 256ull << 20;
        constexpr uint64_t kMinBlockBytes = 16ull << 20;
    }

    void ChunkMeshStore::Shutdown() {
        Clear();
        if (!gpu)
            return;
        for (Page& p : pages) {
            gpu->ForgetBuffer(p.vb.Buffer());
            gpu->ForgetBuffer(p.ext.Buffer());
            p.vb.Destroy(gpu->Dev());
            p.ext.Destroy(gpu->Dev());
        }
        pages.clear();
        gpu->ForgetBuffer(pattern.Buffer());
        gpu->ForgetBuffer(localPattern.Buffer());
        pattern.Destroy(gpu->Dev());
        localPattern.Destroy(gpu->Dev());
        patternQuads = 0;
        for (auto& [old, frames] : retiredPatterns) {
            gpu->ForgetBuffer(old.Buffer());
            old.Destroy(gpu->Dev());
        }
        retiredPatterns.clear();
    }

    bool ChunkMeshStore::EnsurePattern(uint32_t quads) {
        if (quads <= patternQuads && pattern.Buffer())
            return true;
        if (quads > UINT32_MAX - 4095u) return false;
        // Grow with occupied ranges rather than the full reserved vertex page.
        // Geometric growth prevents a fresh index upload on every chunk.
        const uint64_t limit = UINT32_MAX / 6u;
        const uint64_t rounded = (uint64_t{quads} + 4095u) & ~uint64_t{4095u};
        if (rounded > limit) return false;
        uint64_t reserved = rounded;
        for (const Page& page : pages)
            if (page.live) reserved = std::max(reserved, (uint64_t{page.vb.Capacity()} / 4 + 4095u) & ~uint64_t{4095u});
        const uint32_t want = static_cast<uint32_t>(std::min({limit, reserved,
            std::max({rounded, uint64_t{16384}, uint64_t{patternQuads} * 2})}));
        conduit::device& dev = gpu->Dev();
        // Build directly into upload staging, keeping the previous index pattern
        // valid until the replacement is successfully allocated.
        Arena next;
        const auto usage = gpu->SeparateIndexBuffers() ? conduit::buffer_usage::index
            : conduit::buffer_usage::index | conduit::buffer_usage::storage;
        if (want > UINT32_MAX / 6 || !next.Create(dev, want * 6, sizeof(uint32_t), usage, "terrain quad indices"))
            return false;
        gpu->MarkFreshBuffer(next.Buffer());
        auto* data = static_cast<uint8_t*>(gpu->StageBuffer(next, 0, static_cast<uint64_t>(want) * 6 * sizeof(uint32_t)));
        if (!data) {
            gpu->ForgetBuffer(next.Buffer());
            next.Destroy(dev);
            return false;
        }
        WriteQuadIndices(data, 0, want);
        if (pattern.Buffer())
            retiredPatterns.push_back({std::move(pattern), 0});
        pattern = std::move(next);
        patternQuads = want;
        meshEpoch++;
        return true;
    }

    bool ChunkMeshStore::EnsureLocalPattern() {
        if (localPattern.Buffer()) return true;
        Arena next;
        const auto usage = conduit::buffer_usage::index;
        if (!next.Create(gpu->Dev(), kLocalIndexCount, sizeof(uint16_t), usage, "local terrain quad indices"))
            return false;
        gpu->MarkFreshBuffer(next.Buffer());
        auto* dst = static_cast<uint8_t*>(gpu->StageBuffer(next, 0, uint64_t{kLocalIndexCount} * sizeof(uint16_t)));
        if (!dst) {
            gpu->ForgetBuffer(next.Buffer());
            next.Destroy(gpu->Dev());
            return false;
        }
        for (uint32_t q = 0; q < kLocalQuadCount; ++q) {
            const uint16_t b = static_cast<uint16_t>(q * 4);
            const uint16_t indices[6] = {b, uint16_t(b+1), uint16_t(b+2), b, uint16_t(b+2), uint16_t(b+3)};
            std::memcpy(dst + size_t{q} * sizeof(indices), indices, sizeof(indices));
        }
        localPattern = std::move(next);
        return true;
    }

    void ChunkMeshStore::SetVertexStride(uint32_t bytes) {
        if (bytes == vertexStride)
            return;
        DropPages();
        vertexStride = bytes;
    }

    void ChunkMeshStore::SetHalfUvPacking(bool enabled, bool positions) {
        positions &= enabled;
        if (std::ranges::any_of(pages, [&](const Page& page) {
                if (!page.live) return false;
                const auto stride = page.vb.ElementBytes();
                return (!enabled && stride == kHalfUvVertexBytes) ||
                       (!positions && stride == kHalfPositionVertexBytes);
            })) DropPages();
        halfUvPacking = enabled;
        halfPositionPacking = positions;
    }

    void ChunkMeshStore::SetExtension(uint32_t bytesPerVertex, ExtendFn convert) {
        if (bytesPerVertex == extBytes && static_cast<bool>(convert) == static_cast<bool>(extConvert)) {
            extConvert = std::move(convert);
            return;
        }
        DropPages();
        extBytes = bytesPerVertex;
        extConvert = std::move(convert);
    }

    void ChunkMeshStore::DropPages() {
        trimFrames = trimCopyDelay = residencyTick = memoryProbeTick = 0;
        memoryPressure = false;
        chunks.clear();
        blended.clear();
        lods.clear();
        lodGroups.clear();
        ClearSelections();
        NoteAll();
        if (gpu) {
            gpu->Dev().wait_idle();
            for (Page& p : pages) {
                if (!p.live)
                    continue;
                gpu->ForgetBuffer(p.vb.Buffer());
                gpu->ForgetBuffer(p.ext.Buffer());
                p.vb.Destroy(gpu->Dev());
                p.ext.Destroy(gpu->Dev());
                p.live = false;
            }
        }
        pages.clear();
        generation++;
        meshEpoch++;
        formatEpoch++;
    }

    void ChunkMeshStore::Clear() {
        trimFrames = trimCopyDelay = 0;
        meshEpoch++;
        NoteAll();
        chunks.clear();
        blended.clear();
        lods.clear();
        lodGroups.clear();
        ClearSelections();

        for (Page& p : pages) {
            if (!p.live)
                continue;
            p.vb.Reset();
        }
        generation++;
    }

    ChunkMeshStore::Backup ChunkMeshStore::Save() {
        std::vector<Gpu::BufferSource> sources;
        for (Page& p : pages) {
            if (!p.live)
                continue;
            sources.push_back({p.vb.Buffer(), p.vb.BarrierState(), p.vb.Bytes()});
            if (extBytes)
                sources.push_back({p.ext.Buffer(), p.ext.BarrierState(), p.ext.Bytes()});
        }
        Backup out;
        out.blobs = gpu->ReadBuffers(sources);
        return out;
    }

    void ChunkMeshStore::ReleaseGpu() {
        meshEpoch++;
        const auto drop = [&](Arena& a) {
            if (a.Buffer()) {
                gpu->ForgetBuffer(a.Buffer());
                gpu->Dev().destroy(a.Buffer());
            }
            a.Detach();
        };
        for (Page& p : pages) {
            if (!p.live)
                continue;
            drop(p.vb);
            if (extBytes)
                drop(p.ext);
        }
        if (pattern.Buffer()) {
            gpu->ForgetBuffer(pattern.Buffer());
            gpu->Dev().destroy(pattern.Buffer());
        }
        pattern.Detach();
        drop(localPattern);
        for (auto& [old, frames] : retiredPatterns) {
            gpu->ForgetBuffer(old.Buffer());
            old.Destroy(gpu->Dev());
        }
        retiredPatterns.clear();
    }

    bool ChunkMeshStore::Load(Backup&& backup) {
        meshEpoch++;
        size_t next = 0;
        bool ok = true;
        const auto restore = [&](Arena& a) {
            a.Detach();
            if (!a.Rebuild(gpu->Dev())) {
                ok = false;
                return;
            }
            if (next < backup.blobs.size() && !backup.blobs[next].empty())
                gpu->WriteBuffer(a, 0, backup.blobs[next].data(), backup.blobs[next].size());
            next++;
        };
        for (Page& p : pages) {
            if (!p.live)
                continue;
            restore(p.vb);
            if (extBytes)
                restore(p.ext);
        }
        if (patternQuads) {
            const uint32_t quads = patternQuads;
            pattern = Arena{};
            patternQuads = 0;
            ok = EnsurePattern(quads) && ok;
        }
        return ok;
    }

    bool ChunkMeshStore::BuildPage(conduit::device& dev, uint32_t vCap, uint32_t extBytes,
                                   uint32_t vertexStride, Page& p) {
        bool ok =
            p.vb.Create(dev, vCap, vertexStride,
                        conduit::buffer_usage::vertex | conduit::buffer_usage::storage, "chunk vertices");
        if (ok && extBytes)
            ok = p.ext.Create(dev, vCap, extBytes, conduit::buffer_usage::vertex, "chunk vertex extras");
        if (!ok)
            DestroyPage(dev, p);
        return ok;
    }

    void ChunkMeshStore::DestroyPage(conduit::device& dev, Page& p) {
        p.vb.Destroy(dev);
        p.ext.Destroy(dev);
    }

    int ChunkMeshStore::CreatePage(uint32_t minVerts, uint32_t stride) {
        uint64_t block = std::clamp(gpu->Settings().terrainPageBytes, kMinBlockBytes, kBlockBytes);
        {
            conduit::device& dev = gpu->Dev();
            const conduit::adapter_info& adapter = gpu->Caps().adapter;
            if (adapter.type != conduit::adapter_type::discrete || adapter.dedicated_vram < (3ull << 30))
                block = std::min<uint64_t>(block, 64ull << 20);
            const conduit::memory_budget budget = dev.query_memory_budget();
            if (budget.valid && budget.device_budget) {
                const uint64_t free = budget.device_budget > budget.device_usage ? budget.device_budget - budget.device_usage : 0;
                while (block > kMinBlockBytes && block * 3 > free)
                    block /= 2;
            }
        }
        Page p;
        for (;;) {
            const uint64_t perVertex = stride + extBytes;
            const uint32_t verts = static_cast<uint32_t>(std::min<uint64_t>(block / perVertex, 0x7ffffffcu)) & ~3u;
            const uint32_t vCap = std::max(verts, (minVerts + 3u) & ~3u);
            if (BuildPage(gpu->Dev(), vCap, extBytes, stride, p))
                break;
            if (block <= kMinBlockBytes)
                return -1;
            block /= 2;
        }
        gpu->MarkFreshBuffer(p.vb.Buffer());
        gpu->MarkFreshBuffer(p.ext.Buffer());
        p.live = true;
        if (PERLIN_ENV("PERLIN_STATS"))
            std::printf("[gpu] chunk block: %u vertices\n", p.vb.Capacity());
        for (size_t i = 0; i < pages.size(); i++)
            if (!pages[i].live) {
                pages[i] = std::move(p);
                return static_cast<int>(i);
            }
        pages.push_back(std::move(p));
        return static_cast<int>(pages.size()) - 1;
    }

    bool ChunkMeshStore::Alloc(uint32_t v, Chunk& out, uint32_t stride) {
        const auto tryPage = [&](Page& pg, int index) {
            if (!pg.live || pg.retiring || pg.vb.ElementBytes() != stride || pg.vb.LargestFree() < v)
                return false;
            uint32_t vo = 0;
            if (!pg.vb.Alloc(v, vo))
                return false;
            pg.emptyFrames = 0;
            out.page = index;
            out.vOff = vo;
            return true;
        };
        // Keep the usual fast first-fit path; during an explicit contraction
        // prefer occupied pages so newly built meshes do not keep empty arenas alive.
        if (!trimFrames) {
            for (size_t pi = 0; pi < pages.size(); pi++)
                if (tryPage(pages[pi], static_cast<int>(pi))) return true;
        } else {
            size_t best = pages.size();
            uint32_t bestFit = UINT32_MAX;
            bool bestEmpty = true;
            for (size_t pi = 0; pi < pages.size(); ++pi) {
                auto& page = pages[pi];
                if (!page.live || page.retiring || page.vb.ElementBytes() != stride) continue;
                const uint32_t fit = page.vb.BestFitSize(v);
                if (!fit) continue;
                const bool empty = page.vb.Unused();
                if (best == pages.size() || (bestEmpty && !empty) ||
                    (bestEmpty == empty && fit < bestFit)) {
                    best = pi; bestFit = fit; bestEmpty = empty;
                }
            }
            if (best != pages.size() && tryPage(pages[best], static_cast<int>(best))) return true;
        }
        const int created = CreatePage(v, stride);
        return created >= 0 && tryPage(pages[static_cast<size_t>(created)], created);
    }

    void ChunkMeshStore::RequestTrim() {
        // Called after an explicit distance contraction, before selection.
        // Leave live geometry untouched and clear only transient CPU caches.
        ClearSelections();
        caveGeneration = ~0ull;
        caveLastRun = -1e30;
        trimFrames = std::max(120u, gpu ? gpu->Frames() + 8u : 120u);
        trimCopyDelay = 0;
    }

    void ChunkMeshStore::RecordTrimCopies(conduit::command_list& list) {
        // Only after all terrain consumers in this frame have been recorded.
        // No new page, no CPU readback, no remesh, and at most 8 MiB of copies
        // per attempt. External extension streams and LOD are excluded.
        if (!gpu || extBytes || !lods.empty() || pages.size() < 2 ||
            PERLIN_ENV("PERLIN_NO_TERRAIN_EVACUATION") ||
            (gpu->Api() != conduit::api::vulkan && gpu->Api() != conduit::api::d3d12)) return;
        // Ordinary streaming can leave sparse pages even without a distance
        // contraction. Amortize probes and cap routine copies more tightly.
        const bool explicitTrim = trimFrames != 0;
        if (!explicitTrim && (++residencyTick % (memoryPressure ? 60u : 120u)) != 0) return;
        if (!explicitTrim) trimCopyDelay = 0;
        if (trimCopyDelay) { --trimCopyDelay; return; }
        trimCopyDelay = explicitTrim ? 7u : 0u;
        const uint64_t budget = (explicitTrim ? 8ull : memoryPressure ? 4ull : 2ull) << 20;
        size_t source = pages.size();
        uint64_t smallest = budget + 1;
        std::vector<bool> hasBlend(pages.size(), false);
        for (const Chunk* g : blended)
            if (g->page >= 0 && static_cast<size_t>(g->page) < pages.size())
                hasBlend[static_cast<size_t>(g->page)] = true;
        std::unordered_map<uint32_t, uint64_t> freeByStride;
        for (const auto& p : pages)
            if (p.live && !p.retiring && !p.vb.Unused())
                freeByStride[p.vb.ElementBytes()] += p.vb.FreeTotal();
        for (size_t i = pages.size(); i-- > 0;) {
            const auto& p = pages[i];
            if (!p.live || p.retiring || p.vb.Unused() || hasBlend[i]) continue;
            const uint32_t live = p.vb.Capacity() - p.vb.FreeTotal();
            const uint64_t bytes = uint64_t{live} * p.vb.ElementBytes();
            if (live > p.vb.Capacity() / 4 || bytes > budget || bytes >= smallest) continue;
            const uint64_t free = freeByStride[p.vb.ElementBytes()] - p.vb.FreeTotal();
            if (free >= live) { source = i; smallest = bytes; }
        }
        if (source == pages.size()) return;
        Page& old = pages[source];
        const uint32_t stride = old.vb.ElementBytes();
        std::vector<Chunk*> live;
        uint64_t total = 0;
        for (auto& [key, g] : chunks) {
            if (g.page != static_cast<int>(source)) continue;
            // Do not alter translucent draw ordering or sort cache locations.
            if (g.sort) return;
            live.push_back(&g);
            total += g.vCount;
        }
        if (live.empty() || total != old.vb.Capacity() - old.vb.FreeTotal()) return;
        std::sort(live.begin(), live.end(), [](const Chunk* a, const Chunk* b) {
            return a->vCount != b->vCount ? a->vCount > b->vCount : a->vOff < b->vOff;
        });
        std::vector<ArenaAllocation> allocations;
        allocations.reserve(live.size());
        for (const Chunk* g : live) allocations.push_back({g->vOff, g->vCount});
        std::vector<size_t> destinations;
        for (size_t j = 0; j < pages.size(); ++j) {
            const auto& q = pages[j];
            if (j != source && q.live && !q.retiring && !q.vb.Unused() && q.vb.ElementBytes() == stride)
                destinations.push_back(j);
        }
        std::vector<ArenaMove> moves;
        moves.reserve(live.size());
        const auto release = [&](size_t page, uint32_t off, uint32_t n) { pages[page].vb.Free(off, n); };
        if (!PlanArenaEvacuation(allocations, destinations, patternQuads * 4, moves,
                [&](size_t page, uint32_t n) { return pages[page].vb.BestFitSize(n); },
                [&](size_t page, uint32_t n, uint32_t& off) { return pages[page].vb.Alloc(n, off); }, release)) return;
        std::vector<Gpu::ArenaCopy> copies;
        copies.reserve(moves.size());
        for (const auto& m : moves)
            copies.push_back({pages[m.page].vb.Buffer(), uint64_t{m.to} * stride,
                              uint64_t{m.from} * stride, uint64_t{m.count} * stride});
        if (!gpu->RecordArenaCopies(list, old.vb.Buffer(), copies)) {
            for (const auto& m : moves) release(m.page, m.to, m.count);
            return;
        }
        // The queued copies execute after the old draws and before subsequent
        // frames. Publish new indices only after all recording has succeeded.
        for (size_t i = 0; i < moves.size(); ++i) {
            const auto& m = moves[i];
            Chunk& g = *live[i];
            for (auto& offset : g.iOff) offset = RelocatedIndex(offset, m.from, m.to);
            g.vOff = m.to;
            g.page = static_cast<int>(m.page);
            pages[m.page].emptyFrames = 0;
            old.vb.Free(m.from, m.count);
            Note(Key(g.cx, g.cz), false);
        }
        // Keep the old handle alive across in-flight frames; never refill it.
        old.retiring = true;
        old.emptyFrames = 0;
        ++meshEpoch;
        if (PERLIN_ENV("PERLIN_STATS"))
            std::printf("[gpu] evacuated terrain page %zu: %llu copied / %llu reclaimed bytes\n", source,
                        static_cast<unsigned long long>(smallest), static_cast<unsigned long long>(old.vb.Bytes()));
    }

    void ChunkMeshStore::ReleaseEmptyPages() {
        for (size_t i = 0; i < retiredPatterns.size();) {
            if (++retiredPatterns[i].second < static_cast<int>(std::max(8u, gpu->Frames() + 2u))) {
                i++;
                continue;
            }
            gpu->ForgetBuffer(retiredPatterns[i].first.Buffer());
            retiredPatterns[i].first.Destroy(gpu->Dev());
            retiredPatterns.erase(retiredPatterns.begin() + static_cast<std::ptrdiff_t>(i));
        }
        const bool trimming = trimFrames != 0;
        if (trimFrames) --trimFrames;
        if ((memoryProbeTick++ % 120u) == 0 &&
            (gpu->Api() == conduit::api::vulkan || gpu->Api() == conduit::api::d3d12)) {
            const auto b = gpu->Dev().query_memory_budget();
            memoryPressure = TerrainMemoryPressure(memoryPressure, b.valid, b.device_budget, b.device_usage);
        }
        const int idleFrames = static_cast<int>(TerrainIdleFrames(trimming, memoryPressure, gpu->Frames()));
        size_t liveCount = 0;
        for (const Page& p : pages)
            liveCount += p.live ? 1 : 0;
        for (Page& p : pages) {
            if (!p.live)
                continue;
            if (!TerrainPageReclaimable(p.vb.Unused(), liveCount, trimming, memoryPressure, p.retiring)) {
                p.emptyFrames = 0;
                continue;
            }
            if (++p.emptyFrames < (p.retiring ? static_cast<int>(std::max(8u, gpu->Frames() + 2u)) : idleFrames))
                continue;
            gpu->ForgetBuffer(p.vb.Buffer());
            gpu->ForgetBuffer(p.ext.Buffer());
            p.vb.Destroy(gpu->Dev());
            p.ext.Destroy(gpu->Dev());
            p.live = false;
            liveCount--;
            meshEpoch++;
        }
        // Page IDs of live allocations remain unchanged.
        while (!pages.empty() && !pages.back().live) pages.pop_back();
    }

    void ChunkMeshStore::Free(Chunk& c) {
        if (c.page >= 0 && c.page < static_cast<int>(pages.size()) &&
            pages[static_cast<size_t>(c.page)].live) {
            Page& pg = pages[static_cast<size_t>(c.page)];
            pg.vb.Free(c.vOff, c.vCount);
        }
        c.page = -1;
    }

    void ChunkMeshStore::Update(bool lod, int cx, int cz, int size, const Tessellator& tess,
                                uint64_t version) {
        Upload(lod ? lods : chunks, lod, cx, cz, size, tess, version);
    }

    void ChunkMeshStore::Remove(bool lod, int cx, int cz) {
        auto& target = lod ? lods : chunks;
        const auto it = target.find(Key(cx, cz));
        if (it == target.end())
            return;
        meshEpoch++;
        Note(Key(cx, cz), lod);
        if (lod)
            LodDrop(it->second);
        Free(it->second);
        blended.erase(&it->second);
        target.erase(it);
        if (!lod)
            generation++;
    }

    void ChunkMeshStore::Recalc(LodGroup& g) {
        bool first = true;
        for (const Chunk* m : g.members) {
            const float s = static_cast<float>(m->size);
            const float x0 = m->cx * s, z0 = m->cz * s;
            if (first) {
                g.x0 = x0;
                g.z0 = z0;
                g.x1 = x0 + s;
                g.z1 = z0 + s;
                g.minY = m->minY;
                g.maxY = m->maxY;
                first = false;
            } else {
                g.x0 = std::min(g.x0, x0);
                g.z0 = std::min(g.z0, z0);
                g.x1 = std::max(g.x1, x0 + s);
                g.z1 = std::max(g.z1, z0 + s);
                g.minY = std::min(g.minY, m->minY);
                g.maxY = std::max(g.maxY, m->maxY);
            }
        }
    }

    void ChunkMeshStore::LodAdd(const Chunk& chunk) {
        LodGroup& g = lodGroups[Key(chunk.cx >> 3, chunk.cz >> 3)];
        g.members.push_back(&chunk);
        Recalc(g);
    }

    void ChunkMeshStore::LodDrop(const Chunk& chunk) {
        const auto it = lodGroups.find(Key(chunk.cx >> 3, chunk.cz >> 3));
        if (it == lodGroups.end())
            return;
        auto& members = it->second.members;
        const auto at = std::ranges::find(members, &chunk);
        if (at != members.end()) {
            *at = members.back();
            members.pop_back();
        }
        if (members.empty())
            lodGroups.erase(it);
        else
            Recalc(it->second);
    }

    void ChunkMeshStore::Upload(std::unordered_map<int64_t, Chunk>& target, bool lod, int cx, int cz,
                                int size, const Tessellator& tess, uint64_t version) {
        const int64_t key = Key(cx, cz);
        const auto& verts = tess.Vertices();
        auto it = target.find(key);
        if (verts.empty() || tess.Empty()) {
            if (it != target.end()) {
                meshEpoch++;
                Note(key, lod);
                if (lod)
                    LodDrop(it->second);
                Free(it->second);
                blended.erase(&it->second);
                target.erase(it);
                if (!lod)
                    generation++;
            }
            return;
        }
        if (it != target.end() && it->second.version == version)
            return;
        meshEpoch++;
        Note(key, lod);
        if (it != target.end()) {
            if (lod)
                LodDrop(it->second);
            Free(it->second);
            blended.erase(&it->second);
            target.erase(it);
        }

        Chunk g;
        uint32_t quads = 0;
        for (size_t l = 0; l < kRenderLayerCount; l++) {
            g.layerCount[l] = static_cast<uint32_t>(tess.Indices(static_cast<RenderLayer>(l)).size() / 6 * 6);
            quads += g.layerCount[l] / 6;
        }
        if (!quads)
            return;
        g.vCount = quads * 4;
        const auto layout = halfUvPacking && vertexStride == kCompactVertexBytes && !extBytes
            ? PreparedHalfTerrainLayout(tess, halfPositionPacking) : HalfTerrainLayout{};
        bool half = layout.uv;
        bool halfPosition = layout.position;
        uint32_t stride = halfPosition ? kHalfPositionVertexBytes : half ? kHalfUvVertexBytes : vertexStride;
        if (!Alloc(g.vCount, g, stride)) {
            // Additional layout pools may not fit the memory budget. Fall
            // back to the next exact layout before abandoning the upload.
            if (halfPosition) {
                halfPosition = false;
                stride = kHalfUvVertexBytes;
            } else if (half) {
                half = false;
                stride = vertexStride;
            } else return;
            if (!Alloc(g.vCount, g, stride)) {
                if (!half) return;
                half = false;
                stride = vertexStride;
                if (!Alloc(g.vCount, g, stride)) return;
            }
        }
        if (!EnsurePattern((g.vOff + g.vCount) / 4)) {
            Free(g);
            return;
        }
        Page& pg = pages[static_cast<size_t>(g.page)];
        {
            uint32_t q = g.vOff / 4;
            for (size_t l = 0; l < kRenderLayerCount; l++) {
                g.iOff[l] = q * 6;
                q += g.layerCount[l] / 6;
            }
        }

        const uint32_t vertexLimit = static_cast<uint32_t>(verts.size());
        const auto layerIndices = [&](size_t l) {
            return std::span<const uint32_t>(tess.Indices(static_cast<RenderLayer>(l))).first(g.layerCount[l]);
        };

        static constexpr size_t kSortLayers[2] = {static_cast<size_t>(RenderLayer::Translucent),
                                                  static_cast<size_t>(RenderLayer::TranslucentCull)};
        std::shared_ptr<SortCache> sortCache;
        if (g.layerCount[kSortLayers[0]] || g.layerCount[kSortLayers[1]]) {
            sortCache = std::make_shared<SortCache>();
            sortCache->stride = stride;
            const auto& secs = tess.Sections();
            uint32_t cacheQuad = 0;
            for (int s = 0; s < 2; s++) {
                const size_t l = kSortLayers[s];
                const uint32_t layerQuads = g.layerCount[l] / 6;
                sortCache->layerQuads[s] = layerQuads;
                sortCache->firstVertex[s] = g.iOff[l] / 6 * 4;
                if (!layerQuads)
                    continue;
                if (secs.empty()) {
                    sortCache->ranges.push_back({cacheQuad, layerQuads});
                } else {
                    for (const MeshSection& ms : secs) {
                        const uint32_t first = std::min(ms.start[l] / 6, layerQuads);
                        const uint32_t n = std::min(ms.count[l] / 6, layerQuads - first);
                        if (n)
                            sortCache->ranges.push_back({cacheQuad + first, n});
                    }
                }
                cacheQuad += layerQuads;
            }
        }

        // Gather each layer directly from its source indices. Translucent
        // vertices are gathered into their persistent sort cache only once;
        // staging copies that cache even when no initial sort is necessary.
        const auto gather = [&](uint8_t* out, size_t layer) {
            GatherTerrainVertices(out, verts, layerIndices(layer), stride, half, halfPosition);
        };
        static thread_local std::vector<uint8_t> extra;
        extra.clear();
        if (extBytes && extConvert && pg.ext.Buffer()) {
            extConvert(tess, extra);
            if (extra.size() != static_cast<size_t>(vertexLimit) * extBytes)
                extra.clear();
        }
        const auto gatherExt = [&](uint8_t* out, size_t layer) {
            GatherTerrainBytes(out, extra.data(), vertexLimit, layerIndices(layer), extBytes, extBytes);
        };
        if (sortCache) {
            SortCache& sc = *sortCache;
            const uint32_t cacheVerts = (sc.layerQuads[0] + sc.layerQuads[1]) * 4;
            sc.vertices.resize(static_cast<size_t>(cacheVerts) * stride);
            if (!extra.empty())
                sc.ext.resize(static_cast<size_t>(cacheVerts) * extBytes);
            uint32_t at = 0;
            for (int s = 0; s < 2; s++) {
                const uint32_t n = sc.layerQuads[s] * 4;
                if (!n)
                    continue;
                gather(sc.vertices.data() + static_cast<size_t>(at) * stride, kSortLayers[s]);
                if (!sc.ext.empty())
                    gatherExt(sc.ext.data() + static_cast<size_t>(at) * extBytes, kSortLayers[s]);
                at += n;
            }
            sc.centers.resize(static_cast<size_t>(cacheVerts / 4) * 3);
            // Compute centers from the original positions in the exact
            // gathered order, independent of the selected vertex layout.
            size_t center = 0;
            for (size_t l : kSortLayers) {
                const auto indices = layerIndices(l);
                for (size_t i = 0; i + 5 < indices.size(); i += 6) {
                    float c[3] = {0, 0, 0};
                    for (uint32_t v : QuadSources(indices.data() + i, vertexLimit)) {
                        c[0] += verts[v].x;
                        c[1] += verts[v].y;
                        c[2] += verts[v].z;
                    }
                    for (float x : c) sc.centers[center++] = x * 0.25f;
                }
            }
            if (sortKnown) SortQuads(sc, sortX, sortY, sortZ);
        }
        // Do not write translucent geometry twice into write-combined staging.
        // Layer order and offsets are identical to the shared index pattern.
        const auto stageLayers = [&](uint8_t* staged, size_t bytesPer, const std::vector<uint8_t>* cache,
                                     auto&& gatherLayer) {
            size_t cached = 0;
            for (size_t l = 0; l < kRenderLayerCount; ++l) {
                const uint32_t n = g.layerCount[l] / 6 * 4;
                if (!n) continue;
                uint8_t* dst = staged + size_t{g.iOff[l] / 6 * 4 - g.vOff} * bytesPer;
                if (cache && (l == kSortLayers[0] || l == kSortLayers[1])) {
                    const size_t bytes = size_t{n} * bytesPer;
                    std::memcpy(dst, cache->data() + cached, bytes);
                    cached += bytes;
                } else {
                    gatherLayer(dst, l);
                }
            }
        };
        if (uint8_t* staged = static_cast<uint8_t*>(gpu->StageBuffer(
                pg.vb, static_cast<uint64_t>(g.vOff) * stride, static_cast<size_t>(g.vCount) * stride))) {
            stageLayers(staged, stride, sortCache ? &sortCache->vertices : nullptr, gather);
        }
        if (!extra.empty())
            if (uint8_t* staged = static_cast<uint8_t*>(gpu->StageBuffer(
                    pg.ext, static_cast<uint64_t>(g.vOff) * extBytes, static_cast<size_t>(g.vCount) * extBytes))) {
                stageLayers(staged, extBytes, sortCache ? &sortCache->ext : nullptr, gatherExt);
            }

        float lo = tess.boundsLo, hi = tess.boundsHi;
        if (!tess.boundsKnown) {
            lo = hi = verts[0].y;
            for (const Vertex& v : verts) {
                lo = std::min(lo, v.y);
                hi = std::max(hi, v.y);
            }
        }
        g.minY = lo;
        g.maxY = hi;

        const auto& secs = tess.Sections();
        if (secs.empty()) {
            Section whole{lo, hi, 0, {}, {}};
            for (size_t l = 0; l < kRenderLayerCount; l++) {
                whole.start[l] = 0;
                whole.count[l] = g.layerCount[l];
            }
            g.sections.push_back(whole);
        } else {
            g.sections.reserve(secs.size());
            for (const MeshSection& ms : secs) {
                Section section{
                    static_cast<float>(ms.sy * 16), static_cast<float>(ms.sy * 16 + 16), ms.sy, {}, {}};
                for (size_t l = 0; l < kRenderLayerCount; l++) {
                    section.start[l] = ms.start[l];
                    section.count[l] = ms.count[l];
                }
                section.split = ms.split;
                section.faces = ms.faces;
                g.sections.push_back(section);
            }
        }
        g.cx = cx;
        g.cz = cz;
        g.size = size;
        g.version = version;
        if (!lod)
            g.sort = std::move(sortCache);
        {
            const auto& vis = tess.Visibility();
            if (!vis.empty() && vis.size() <= 32) {
                g.visMin = vis.front().sy;
                for (const SectionVis& v : vis)
                    g.conn.push_back(v.conn);
            }
        }
        if (!lod)
            generation++;
        Chunk& stored = target[key] = std::move(g);
        if (!lod && (stored.layerCount[static_cast<size_t>(RenderLayer::Translucent)] ||
                     stored.layerCount[static_cast<size_t>(RenderLayer::TranslucentCull)]))
            blended.insert(&stored);
        if (lod)
            LodAdd(stored);
    }

    std::array<QuadSpan, 2> ChunkMeshStore::SortQuads(SortCache& sc, float x, float y, float z) const {
        const size_t quadBytes = size_t{sc.stride} * 4;
        const size_t extQuad = sc.ext.empty() ? 0 : static_cast<size_t>(extBytes) * 4;
        static thread_local std::vector<QuadSortKey> keys;
        static thread_local std::vector<uint8_t> scratch;
        static thread_local std::vector<uint8_t> extScratch;
        static thread_local std::vector<float> centreScratch;
        std::array<QuadSpan, 2> changed{};
        for (const SortCache::Range& r : sc.ranges) {
            if (r.quads < 2) continue;
            keys.resize(r.quads);
            for (uint32_t i = 0; i < r.quads; i++) {
                const float* c = &sc.centers[static_cast<size_t>(r.quad + i) * 3];
                const float dx = c[0] - x, dy = c[1] - y, dz = c[2] - z;
                keys[i] = {dx * dx + dy * dy + dz * dz, i};
            }
            const QuadSpan span = SortQuadKeys(keys);
            if (!span) continue;
            const size_t layer = r.quad < sc.layerQuads[0] ? 0 : 1;
            const uint32_t layerQuad = r.quad - (layer ? sc.layerQuads[0] : 0);
            changed[layer].Include({layerQuad + span.first, layerQuad + span.end});
            PermuteQuadSpan(sc.vertices.data() + size_t{r.quad} * quadBytes, quadBytes, keys, span, scratch);
            PermuteQuadSpan(sc.centers.data() + size_t{r.quad} * 3, 3, keys, span, centreScratch);
            if (extQuad)
                PermuteQuadSpan(sc.ext.data() + size_t{r.quad} * extQuad, extQuad, keys, span, extScratch);
        }
        sc.x = x;
        sc.y = y;
        sc.z = z;
        return changed;
    }

    void ChunkMeshStore::ResortTranslucent(float x, float y, float z) {
        // Rotation alone cannot affect the distance-based sort. After an
        // exhaustive pass, an identical position/mesh epoch has no due work.
        if (sortKnown && sortSettled && sortEpoch == meshEpoch && x == sortX && y == sortY && z == sortZ)
            return;
        sortSettled = false;
        sortX = x;
        sortY = y;
        sortZ = z;
        sortKnown = true;
        if (!gpu)
            return;
        static constexpr float kRadius = 80.0f;
        static constexpr float kMove = 1.0f;
        static constexpr size_t kBudgetBytes = 512u << 10;
        static thread_local std::vector<std::pair<float, const Chunk*>> due;
        due.clear();
        for (const Chunk* c : blended) {
            if (!c->sort || c->page < 0)
                continue;
            const SortCache& sc = *c->sort;
            const float mx = sc.x - x, my = sc.y - y, mz = sc.z - z;
            if (mx * mx + my * my + mz * mz < kMove * kMove)
                continue;
            const float half = static_cast<float>(c->size) * 0.5f;
            const float dx = static_cast<float>(c->cx * c->size) + half - x;
            const float dz = static_cast<float>(c->cz * c->size) + half - z;
            const float dy = std::clamp(y, c->minY, c->maxY) - y;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > kRadius * kRadius)
                continue;
            due.push_back({d2, c});
        }
        sortEpoch = meshEpoch;
        sortSettled = true;
        if (due.empty())
            return;
        std::sort(due.begin(), due.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        size_t spent = 0;
        for (const auto& [d2, c] : due) {
            if (spent >= kBudgetBytes) {
                sortSettled = false; // Deferred chunks must still be visited next frame.
                break;
            }
            SortCache& sc = *c->sort;
            const auto changed = SortQuads(sc, x, y, z);
            if (!changed[0] && !changed[1])
                continue;
            ++translucentRevision;
            Page& pg = pages[static_cast<size_t>(c->page)];
            // Keep the existing sorting budget/schedule, even though unchanged
            // layers no longer need a GPU upload.
            uint32_t at = 0;
            for (int s = 0; s < 2; s++) {
                const uint32_t n = sc.layerQuads[s] * 4;
                if (!n)
                    continue;
                const size_t bytes = static_cast<size_t>(n) * sc.stride;
                const QuadSpan span = changed[s];
                const size_t first = size_t{span.first} * 4;
                const size_t count = size_t{span.Count()} * 4;
                if (span)
                    gpu->WriteBuffer(pg.vb, (uint64_t{sc.firstVertex[s]} + first) * sc.stride,
                                     sc.vertices.data() + (at + first) * sc.stride, count * sc.stride);
                spent += bytes;
                if (!sc.ext.empty() && pg.ext.Buffer()) {
                    const size_t extSize = static_cast<size_t>(n) * extBytes;
                    if (span)
                        gpu->WriteBuffer(pg.ext, (uint64_t{sc.firstVertex[s]} + first) * extBytes,
                                         sc.ext.data() + (at + first) * extBytes, count * extBytes);
                    spent += extSize;
                }
                at += n;
            }
        }
    }

    uint64_t ChunkMeshStore::VertexBytes() const {
        uint64_t total = 0;
        for (const Page& p : pages)
            if (p.live)
                total += p.vb.Bytes();
        return total;
    }

    uint64_t ChunkMeshStore::PackedVertexBytes() const {
        uint64_t total = 0;
        for (const Page& p : pages)
            if (p.live && (p.vb.ElementBytes() == kHalfUvVertexBytes ||
                           p.vb.ElementBytes() == kHalfPositionVertexBytes)) total += p.vb.Bytes();
        return total;
    }

    uint64_t ChunkMeshStore::IndexBytes() const {
        return static_cast<uint64_t>(patternQuads) * 6 * sizeof(uint32_t) +
               (localPattern.Buffer() ? uint64_t{kLocalIndexCount} * sizeof(uint16_t) : 0);
    }

    bool ChunkMeshStore::SectionReached(int sx, int sy, int sz, bool caveCulling) const {
        if (!caveCulling)
            return true;
        const auto it = chunks.find(Key(sx, sz));
        if (it == chunks.end() || it->second.secVis == ~0u)
            return true;
        const int bit = sy - it->second.visMin;
        return bit < 0 || bit >= 32 || (it->second.secVis & (1u << bit)) != 0;
    }

    void ChunkMeshStore::ClearSelections() {
        // These calls accompany a world/mesh-format reset, not an individual mesh upload. Give back
        // peak-world capacities here; ordinary queries retain them to avoid per-frame allocations.
        for (SelectionCache& selection : selections)
            selection = SelectionCache{};
        // World/format reset: no reason to retain the previous world's BFS high-water scratch.
        std::vector<const Chunk*>().swap(caveGrid);
        caveTraversal = CaveTraversal{};
    }

    void ChunkMeshStore::Select(const Frustum& frustum, float camX, float camY, float camZ, int cullRadius,
                                bool caveCulling, double now, bool translucentOnly) {
        // UpdateCave has its own time/generation gate. It must run before the cache check so a delayed
        // connectivity refresh invalidates selection even when the camera and mesh epoch are unchanged.
        if (caveCulling && !chunks.empty())
            UpdateCave(camX, camY, camZ, now);
        selected = translucentOnly ? 1 : 0;
        SelectionCache& selection = selections[selected];
        const std::array<float, 3> camera{camX, camY, camZ};
        if (selection.valid && selection.meshEpoch == meshEpoch && selection.caveEpoch == caveEpoch &&
            selection.radius == cullRadius && selection.caveCulling == caveCulling &&
            std::memcmp(selection.camera.data(), camera.data(), sizeof(camera)) == 0 &&
            std::memcmp(selection.frustum.planes, frustum.planes, sizeof(frustum.planes)) == 0) {
            selection.reused = true;
            return;
        }
        selection.valid = false;
        selection.reused = false;
        selection.meshEpoch = meshEpoch;
        selection.caveEpoch = caveEpoch;
        selection.frustum = frustum;
        selection.camera = camera;
        selection.radius = cullRadius;
        selection.caveCulling = caveCulling;
        for (RunCache& cache : selection.runs)
            cache.valid = false;
        selectionBuilds++;
        auto& visible = selection.visible;
        auto& visibleSections = selection.sections;
        const auto hasBlend = [](const Chunk& g) {
            return g.layerCount[static_cast<size_t>(RenderLayer::Translucent)] ||
                   g.layerCount[static_cast<size_t>(RenderLayer::TranslucentCull)];
        };
        visible.clear();
        visibleSections.clear();
        if (chunks.empty() && lods.empty()) {
            selection.valid = true;
            return;
        }
        const int cullCx = static_cast<int>(std::floor(camX / 16.0f)),
                  cullCz = static_cast<int>(std::floor(camZ / 16.0f));
        const auto consider = [&](const Chunk& g) {
            if (g.page < 0 || g.sections.empty())
                return;
            if (cullRadius > 0) {
                if (!InJavaViewDistance(cullCx, cullCz, g.cx, g.cz, cullRadius))
                    return;
            }
            const float x0 = g.cx * 16.0f, z0 = g.cz * 16.0f;
            const uint8_t mask = FrustumPlaneMask(frustum.planes, x0, g.minY, z0, x0 + 16.0f, g.maxY, z0 + 16.0f);
            if (mask == kFrustumOutside)
                return;
            const float dx = x0 + 8.0f - camX, dz = z0 + 8.0f - camZ;
            visible.push_back({dx * dx + dz * dz, &g,
                               mask && g.size != 16 ? kAllFrustumPlanes : mask});
        };
        if (translucentOnly) {
            for (const Chunk* chunk : blended)
                consider(*chunk);
        } else {
            for (const auto& entry : chunks)
                consider(entry.second);
        }

        std::ranges::sort(visible,
                          [](const Visible& x, const Visible& y) { return x.distance < y.distance; });
        const size_t realCount = visible.size();
        for (const auto& [gkey, group] : lodGroups) {
            const auto groupResult =
                frustum.Test(group.x0, group.minY, group.z0, group.x1, group.maxY, group.z1);
            if (groupResult == Frustum::Result::Outside)
                continue;
            for (const Chunk* g : group.members) {
                if (g->page < 0 || g->sections.empty() || (translucentOnly && !hasBlend(*g)))
                    continue;
                const float s = static_cast<float>(g->size);
                const float x0 = g->cx * s, z0 = g->cz * s;
                uint8_t mask = 0;
                if (groupResult != Frustum::Result::Inside) {
                    mask = FrustumPlaneMask(frustum.planes, x0, g->minY, z0, x0 + s, g->maxY, z0 + s);
                    if (mask == kFrustumOutside)
                        continue;
                }
                const float dx = x0 + s * 0.5f - camX, dz = z0 + s * 0.5f - camZ;
                visible.push_back({dx * dx + dz * dz, g, mask});
            }
        }
        std::sort(visible.begin() + static_cast<std::ptrdiff_t>(realCount), visible.end(),
                  [](const Visible& x, const Visible& y) {
                      if (x.chunk->page != y.chunk->page)
                          return x.chunk->page < y.chunk->page;
                      return x.chunk->iOff[0] < y.chunk->iOff[0];
                  });
        for (Visible& item : visible) {
            const Chunk& g = *item.chunk;
            const float x0 = g.cx * static_cast<float>(g.size), z0 = g.cz * static_cast<float>(g.size);
            const float extent = static_cast<float>(g.size);
            item.secBegin = static_cast<uint32_t>(visibleSections.size());
            for (const Section& sec : g.sections) {
                if (caveCulling && g.secVis != ~0u) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32 && !(g.secVis & (1u << bit)))
                        continue;
                }
                if (!FrustumSectionVisible(frustum.planes, item.planeMask, x0, g.minY, g.maxY, z0,
                                           sec.minY, sec.maxY, x0 + extent, z0 + extent))
                    continue;
                visibleSections.push_back(&sec);
            }
            item.secEnd = static_cast<uint32_t>(visibleSections.size());
        }
        selection.valid = true;
    }

    void ChunkMeshStore::BuildCullRecords(RenderLayer layer, std::vector<CullRecord>& records,
                                          std::vector<CullBucket>& buckets, bool caveCulling, bool append) const {
        if (!append) records.clear();
        buckets.clear();
        const size_t base = records.size();
        const size_t slot = static_cast<size_t>(layer);
        const auto add = [&](const Chunk& g, bool lod) {
            if (g.page < 0 || !g.layerCount[slot])
                return;
            const float s = static_cast<float>(g.size);
            const float x0 = g.cx * s, z0 = g.cz * s;
            for (const Section& sec : g.sections) {
                if (!sec.count[slot])
                    continue;
                CullRecord r{};
                r.minX = x0;
                r.minY = sec.minY;
                r.minZ = z0;
                r.maxX = x0 + s;
                r.maxY = sec.maxY;
                r.maxZ = z0 + s;
                r.first = g.iOff[slot] + sec.start[slot];
                r.count = sec.count[slot];
                r.chunkX = g.cx;
                r.chunkZ = g.cz;
                if (caveCulling && !lod && g.secVis != ~0u) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32 && !(g.secVis & (1u << bit)))
                        r.flags |= 1u;
                }
                if (lod)
                    r.flags |= 2u;
                // The final shader record's reserved word can hold the page
                // during sorting, then be cleared before upload. No second
                // array of full records or layer-to-global copy is required.
                r.pad = static_cast<uint32_t>(g.page);
                records.push_back(r);
            }
        };
        for (const auto& entry : chunks)
            add(entry.second, false);
        for (const auto& entry : lods)
            add(entry.second, true);
        std::sort(records.begin() + static_cast<std::ptrdiff_t>(base), records.end(),
                  [](const CullRecord& a, const CullRecord& b) {
                      return a.pad != b.pad ? a.pad < b.pad : a.first < b.first;
                  });
        for (size_t i = base; i < records.size(); ++i) {
            CullRecord& r = records[i];
            if (buckets.empty() || buckets.back().page != r.pad)
                buckets.push_back({r.pad, static_cast<uint32_t>(i), 0});
            buckets.back().count++;
            r.pad = 0;
        }
    }

    void ChunkMeshStore::CollectRuns(RenderLayer layer, bool farToNear, std::vector<Run>& out, const float* faceCamera) {
        const auto view = CollectRunsView(layer, farToNear, out, faceCamera);
        if (view.empty())
            out.clear();
        else if (view.data() != out.data() || view.size() != out.size())
            out.assign(view.begin(), view.end());
    }

    std::span<const ChunkMeshStore::Run> ChunkMeshStore::CollectRunsView(
        RenderLayer layer, bool farToNear, std::vector<Run>& scratch, const float* faceCamera) {
        SelectionCache& selection = selections[selected];
        // An upload/unload can invalidate the stored pointers. The normal frame calls Select first;
        // also make a caller that skipped it safe rather than dereferencing old section storage.
        if (!selection.valid || selection.meshEpoch != meshEpoch || selection.caveEpoch != caveEpoch) {
            scratch.clear();
            return scratch;
        }
        // A moving camera or incoming mesh stream normally changes selection every frame. Keep that
        // path's single output write; admit a run cache only after this selection is reused.
        if (!selection.reused) {
            BuildRuns(selection, layer, farToNear, scratch, faceCamera);
            runBuilds++;
            return scratch;
        }
        RunCache& cache = selection.runs[static_cast<size_t>(layer)];
        const bool faceCull = faceCamera != nullptr;
        if (!cache.valid || cache.farToNear != farToNear || cache.faceCull != faceCull ||
            (faceCull && std::memcmp(cache.camera.data(), faceCamera, sizeof(cache.camera)) != 0)) {
            BuildRuns(selection, layer, farToNear, cache.runs, faceCamera);
            cache.farToNear = farToNear;
            cache.faceCull = faceCull;
            if (faceCull)
                std::copy_n(faceCamera, 3, cache.camera.data());
            cache.valid = true;
            runBuilds++;
        }
        return cache.runs;
    }

    void ChunkMeshStore::BuildRuns(const SelectionCache& selection, RenderLayer layer, bool farToNear,
                                  std::vector<Run>& out, const float* faceCamera) const {
        out.clear();
        const auto& visible = selection.visible;
        const auto& visibleSections = selection.sections;
        const size_t slot = static_cast<size_t>(layer);
        const int split = SplitSlot(layer);
        const auto push = [&](uint32_t page, uint32_t start, uint32_t count) {
            if (!out.empty() && out.back().page == page && out.back().first + out.back().count == start)
                out.back().count += count;
            else
                out.push_back({page, start, count});
        };
        const auto emit = [&](const Visible& item) {
            const Chunk& g = *item.chunk;
            if (!g.layerCount[slot])
                return;
            for (uint32_t i = item.secBegin; i < item.secEnd; i++) {
                const Section& sec = *visibleSections[i];
                if (!sec.count[slot])
                    continue;
                const uint32_t first = g.iOff[slot] + sec.start[slot];
                if (faceCamera && split >= 0 && sec.split) {
                    const auto& faces = sec.faces[static_cast<size_t>(split)];
                    uint32_t sum = 0;
                    for (uint32_t n : faces)
                        sum += n;
                    if (sum == sec.count[slot]) {
                        // Face groups: 0 +x, 1 +y, 2 +z, 3 any, 4 -z, 5 -y, 6 -x, by the side the camera must be on.
                        constexpr float m = 0.5f;
                        const float s = static_cast<float>(g.size);
                        const float x0 = static_cast<float>(g.cx) * s, z0 = static_cast<float>(g.cz) * s;
                        const float* c = faceCamera;
                        uint32_t mask = 1u << 3;
                        if (c[0] > x0 - m)
                            mask |= 1u << 0;
                        if (c[1] > sec.minY - m)
                            mask |= 1u << 1;
                        if (c[2] > z0 - m)
                            mask |= 1u << 2;
                        if (c[2] < z0 + s + m)
                            mask |= 1u << 4;
                        if (c[1] < sec.maxY + m)
                            mask |= 1u << 5;
                        if (c[0] < x0 + s + m)
                            mask |= 1u << 6;
                        uint32_t offset = first;
                        for (int k = 0; k < kFaceGroups; k++) {
                            const uint32_t n = faces[static_cast<size_t>(k)];
                            if (n && (mask & (1u << k)))
                                push(static_cast<uint32_t>(g.page), offset, n);
                            offset += n;
                        }
                        continue;
                    }
                }
                push(static_cast<uint32_t>(g.page), first, sec.count[slot]);
            }
        };
        if (farToNear) {
            for (auto it = visible.rbegin(); it != visible.rend(); ++it)
                emit(*it);
            return;
        }
        constexpr float kNearSq = 40.0f * 40.0f;
        size_t i = 0;
        for (; i < visible.size() && visible[i].distance <= kNearSq; i++)
            emit(visible[i]);
        const size_t nearRuns = out.size();
        for (; i < visible.size(); i++)
            emit(visible[i]);
        if (out.size() - nearRuns < 2)
            return;
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(nearRuns), out.end(),
                  [](const Run& a, const Run& b) {
                      return a.page != b.page ? a.page < b.page : a.first < b.first;
                  });
        size_t w = nearRuns;
        for (size_t r = nearRuns; r < out.size(); r++) {
            if (w > nearRuns && out[w - 1].page == out[r].page &&
                out[w - 1].first + out[w - 1].count == out[r].first)
                out[w - 1].count += out[r].count;
            else
                out[w++] = out[r];
        }
        out.resize(w);
    }

    void ChunkMeshStore::UpdateCave(float camX, float camY, float camZ, double now) {
        const int ccx = static_cast<int>(std::floor(camX / 16.0f)),
                  ccz = static_cast<int>(std::floor(camZ / 16.0f));
        const int csy = static_cast<int>(std::floor(camY / 16.0f));
        const bool camMoved = caveCam[0] != ccx || caveCam[1] != csy || caveCam[2] != ccz;
        if (!camMoved) {
            if (caveGeneration == generation)
                return;
            if (now - caveLastRun < 0.15)
                return;
        }
        caveLastRun = now;
        caveEpoch++;

        int minX = INT_MAX, maxX = INT_MIN, minZ = INT_MAX, maxZ = INT_MIN, minS = INT_MAX, maxS = INT_MIN;
        bool allData = true;
        for (auto& entry : chunks) {
            Chunk& g = entry.second;
            g.secVis = ~0u;
            if (g.conn.empty()) {
                allData = false;
                continue;
            }
            minX = std::min(minX, g.cx);
            maxX = std::max(maxX, g.cx);
            minZ = std::min(minZ, g.cz);
            maxZ = std::max(maxZ, g.cz);
            minS = std::min(minS, g.visMin);
            maxS = std::max(maxS, g.visMin + static_cast<int>(g.conn.size()) - 1);
        }
        caveGeneration = generation;
        caveCam[0] = ccx;
        caveCam[1] = csy;
        caveCam[2] = ccz;
        if (!allData || minX > maxX || minS > maxS)
            return;
        minS = std::min(minS, csy);
        maxS = std::max(maxS, csy);
        if (ccx < minX || ccx > maxX || ccz < minZ || ccz > maxZ)
            return;
        const int W = maxX - minX + 1, D = maxZ - minZ + 1, H = maxS - minS + 1;
        if (H > 32)
            return;

        caveGrid.assign(static_cast<size_t>(W) * D, nullptr);
        for (const auto& entry : chunks)
            caveGrid[static_cast<size_t>(entry.second.cz - minZ) * W + (entry.second.cx - minX)] = &entry.second;

        const auto reached = caveTraversal.Walk(W, D, H, ccx - minX, ccz - minZ, csy - minS,
            [&](size_t column, int section) -> uint16_t {
                const Chunk* g = caveGrid[column];
                if (!g) return 0x7fffu;
                const int i = section + minS - g->visMin;
                if (i < 0 || i >= static_cast<int>(g->conn.size())) return 0x7fffu;
                return g->conn[static_cast<size_t>(i)];
            });
        for (auto& entry : chunks) {
            Chunk& g = entry.second;
            const uint32_t col = reached[static_cast<size_t>(g.cz - minZ) * W + (g.cx - minX)];
            const int shift = g.visMin - minS;
            g.secVis = shift >= 0 ? (col >> shift) : (col << -shift);
        }
    }
}
