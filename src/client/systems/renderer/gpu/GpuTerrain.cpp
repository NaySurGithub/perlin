#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/gpu/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/TerrainWorkPolicy.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/TerrainFaceSummary.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"

#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <unordered_set>

namespace perlin::gpu {
    extern const unsigned char kTerrainGraphDxil[];
    extern const size_t kTerrainGraphDxilSize;

    namespace {
        struct Params {
            float planes[6][4];
            float camera[4];
            float clipRow[4][4];
            uint32_t recordCount;
            int32_t cullRadius;
            int32_t cameraChunkX;
            int32_t cameraChunkZ;
            uint32_t hizLevels;
            uint32_t depthWidth;
            uint32_t depthHeight;
            uint32_t options;
            uint32_t hizOffsets[16];
        };
        static_assert(sizeof(Params) == 272, "Params must match CullParams in terrain_cull.slang");

        struct CullPush {
            uint32_t mode, bucketCount, hizValid, chunkCount;
            uint32_t sliceFirst = 0, sliceEnd = 0, pad0 = 0, pad1 = 0;
            float planes[6][4] = {};
        };
        static_assert(sizeof(CullPush) == 128, "CullPush must match PushData in terrain_cull.slang");
        struct HizPush {
            uint32_t srcWidth, srcHeight, dstWidth, dstHeight, srcOffset, fromDepth, outputLevels, pad;
            uint32_t dstOffsets[4];
        };
        static_assert(sizeof(HizPush) == 48);

        constexpr uint32_t kFlagLod = 1u, kRowSharedLayers = 2u;
        constexpr uint32_t kOptFaces = 1u, kOptCave = 2u, kOptHiz = 4u;
        constexpr uint32_t kCommandBytes = 5 * sizeof(uint32_t);
        constexpr uint32_t kOtherGroup = 3;
        constexpr float kFaceMargin = 0.5f;

        conduit::shader_handle MakeCompute(Gpu& g, const char* name) {
            const conduit::shader_library& library = g.Library();
            const conduit::program_info* info = library.find(name);
            if (!info)
                return {};
            const conduit::shader_target target = g.ShaderTarget();
            const auto code = library.code(*info, conduit::shader_stage::compute, target);
            if (code.empty())
                return {};
            conduit::shader_desc sd;
            sd.stage = conduit::shader_stage::compute;
            sd.format = conduit::shader_library::format_for(target);
            sd.code = code;
            sd.entry = conduit::shader_library::entry_for(conduit::shader_stage::compute, target);
            sd.name = name;
            return g.Dev().create_shader(sd);
        }

        uint32_t MaxRuns(const GpuTerrain::Record& r) {
            uint32_t groups = 0, total = 0;
            for (uint32_t n : r.faces) {
                groups += n != 0;
                total += n;
            }
            // Include the possible subdivisions of unusually large sections.
            return LocalRunBound(total, std::min(groups, 4u));
        }
    }

    namespace {
        conduit::buffer_handle MakeBuffer(Gpu& g, uint64_t bytes, conduit::buffer_usage usage, uint32_t stride,
                                          const char* name) {
            conduit::buffer_desc b;
            b.size = std::max<uint64_t>(bytes, 16);
            b.usage = usage;
            b.memory = conduit::memory_class::gpu_only;
            b.stride = stride;
            b.cross_queue = g.Settings().asyncTerrainCompute;
            b.name = name;
            return g.Dev().create_buffer(b);
        }

        void Drop(Gpu& g, conduit::buffer_handle& b) {
            if (!b)
                return;
            g.ForgetBuffer(b);
            g.Dev().destroy(b);
            b = {};
        }
    }

    int GpuTerrain::LayerSlot(RenderLayer layer) {
        for (size_t i = 0; i < kLayers.size(); i++)
            if (kLayers[i] == layer)
                return static_cast<int>(i);
        return -1;
    }

    uint32_t GpuTerrain::VisibleFaces(const Record& r, const float c[3], float m) {
        uint32_t mask = 1u << kOtherGroup;
        if (c[0] > r.minX - m)
            mask |= 1u << 0;
        if (c[1] > r.minY - m)
            mask |= 1u << 1;
        if (c[2] > r.minZ - m)
            mask |= 1u << 2;
        if (c[2] < r.maxZ + m)
            mask |= 1u << 4;
        if (c[1] < r.maxY + m)
            mask |= 1u << 5;
        if (c[0] < r.maxX + m)
            mask |= 1u << 6;
        return mask;
    }

    uint32_t GpuTerrain::Runs(const Record& r, uint32_t mask, uint32_t first[4], uint32_t count[4]) {
        uint32_t runs = 0, offset = r.first;
        bool open = false;
        for (uint32_t g = 0; g < kFaceGroups; g++) {
            const uint32_t n = r.faces[g];
            if (n && (mask & (1u << g))) {
                if (open) {
                    count[runs - 1] += n;
                } else if (runs < 4) {
                    first[runs] = offset;
                    count[runs] = n;
                    runs++;
                    open = true;
                }
            } else if (n) {
                open = false;
            }
            offset += n;
        }
        return runs;
    }

    bool GpuTerrain::CreatePipelines() {
        conduit::device& dev = gpu->Dev();
        cullShader = MakeCompute(*gpu, "terrain_cull");
        hizShader = MakeCompute(*gpu, "hiz_build");
        if (!cullShader || !hizShader)
            return false;
        const auto cs = conduit::shader_stage::compute;
        const conduit::bind_layout_entry cullEntries[] = {
            {0, conduit::binding_type::storage_buffer, cs},    {1, conduit::binding_type::storage_buffer, cs},
            {2, conduit::binding_type::storage_buffer, cs},    {3, conduit::binding_type::storage_buffer_rw, cs},
            {4, conduit::binding_type::storage_buffer_rw, cs}, {5, conduit::binding_type::storage_buffer_rw, cs},
            {6, conduit::binding_type::storage_buffer_rw, cs}, {7, conduit::binding_type::storage_buffer_rw, cs},
            {8, conduit::binding_type::uniform_buffer, cs},    {9, conduit::binding_type::storage_buffer, cs},
            {10, conduit::binding_type::storage_buffer_rw, cs},
        };
        conduit::bind_layout_desc bl;
        bl.entries = cullEntries;
        bl.name = "terrain cull bindings";
        cullLayout = dev.create_bind_layout(bl);
        const conduit::bind_layout_entry hizEntries[] = {
            {0, conduit::binding_type::sampled_texture, cs},
            {1, conduit::binding_type::storage_buffer_rw, cs},
        };
        bl.entries = hizEntries;
        bl.name = "depth pyramid bindings";
        hizLayout = dev.create_bind_layout(bl);

        conduit::pipeline_layout_desc pl;
        pl.sets[0] = cullLayout;
        pl.push_constant_bytes = sizeof(CullPush);
        pl.push_constant_stages = cs;
        pl.name = "terrain cull layout";
        cullPipelineLayout = dev.create_pipeline_layout(pl);
        pl.sets[0] = hizLayout;
        pl.push_constant_bytes = sizeof(HizPush);
        pl.name = "depth pyramid layout";
        hizPipelineLayout = dev.create_pipeline_layout(pl);

        conduit::compute_pipeline_desc cp;
        cp.compute = cullShader;
        cp.layout = cullPipelineLayout;
        cp.name = "terrain_cull";
        cullPipeline = dev.create_compute_pipeline(cp);
        cp.compute = hizShader;
        cp.layout = hizPipelineLayout;
        cp.name = "hiz_build";
        hizPipeline = dev.create_compute_pipeline(cp);
        return cullLayout && hizLayout && cullPipelineLayout && hizPipelineLayout && cullPipeline && hizPipeline;
    }

    bool GpuTerrain::Init(Gpu& g, ChunkMeshStore& store) {
        Shutdown();
        gpu = &g;
        meshes = &store;
        const conduit::device_features& f = g.Caps().features;
        if (!f.multi_draw_indirect || !f.draw_indirect_count || !f.compute_dispatch || !f.indexed_indirect)
            return false;
        if (!CreatePipelines())
            return false;
        conduit::device& dev = g.Dev();
        const uint32_t frames = std::max(1u, g.Frames());
        for (uint32_t i = 0; i < frames; i++) {
            conduit::buffer_desc bd;
            bd.size = 512;
            bd.usage = conduit::buffer_usage::uniform;
            bd.memory = conduit::memory_class::upload;
            bd.cross_queue = g.Settings().asyncTerrainCompute;
            bd.name = "terrain cull params";
            const conduit::buffer_handle b = dev.create_buffer(bd);
            uint8_t* map = b ? dev.map(b) : nullptr;
            if (!map)
                return false;
            paramBuffers.push_back(b);
            paramMaps.push_back(map);
        }
        groups.assign(frames, {});
        paramSnapshots.resize(frames);
        if (!EnsureRecordCapacity(16384) || !EnsureBuckets(64) || !EnsureCaveCapacity(4096))
            return false;
        chunkTable = MakeBuffer(g, 512 * sizeof(ChunkRow), conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst,
                                sizeof(ChunkRow), "terrain chunk table");
        if (!chunkTable)
            return false;
        chunkTableCapacity = 512;
        TryWorkGraph();
        store.TrackChanges(true);
        resync = true;
        ready = true;
        return true;
    }

    void GpuTerrain::Shutdown() {
        if (meshes)
            meshes->TrackChanges(false);
        if (gpu) {
            conduit::device& dev = gpu->Dev();
            for (conduit::bind_group_handle h : groups)
                dev.destroy(h);
            dev.destroy(graphPipeline);
            for (conduit::buffer_handle b : {recordBuffer, visibility, bucketBuffer, caveBuffer, commandsEarly,
                                             commandsLate, counts, hiz, chunkTable, commandsShadow})
                if (b) {
                    gpu->ForgetBuffer(b);
                    dev.destroy(b);
                }
            for (conduit::buffer_handle b : paramBuffers)
                dev.destroy(b);
            dev.destroy(cullPipeline);
            dev.destroy(hizPipeline);
            dev.destroy(cullPipelineLayout);
            dev.destroy(hizPipelineLayout);
            dev.destroy(cullLayout);
            dev.destroy(hizLayout);
            dev.destroy(cullShader);
            dev.destroy(hizShader);
        }
        *this = GpuTerrain{};
    }

    bool GpuTerrain::EnsureRecordCapacity(uint32_t wanted) {
        if (wanted <= recordCapacity)
            return true;
        uint32_t size = std::max(recordCapacity, 16384u);
        while (size < wanted)
            size *= 2;
        Drop(*gpu, recordBuffer);
        Drop(*gpu, visibility);
        const auto storage = conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst;
        recordBuffer = MakeBuffer(*gpu, uint64_t{size} * sizeof(Record), storage, sizeof(Record), "terrain records");
        visibility = MakeBuffer(*gpu, uint64_t{size} * 4, storage, 4, "terrain visibility");
        if (!recordBuffer || !visibility)
            return false;
        recordCapacity = size;
        mirror.resize(size, Record{});
        const std::vector<uint32_t> zeros(size, 0u);
        gpu->WriteBuffer(visibility, conduit::state::shader_write, 0, zeros.data(), zeros.size() * 4);
        if (RecordCount())
            dirtyRanges.push_back({0, RecordCount()});
        groupsDirty = true;
        return true;
    }

    bool GpuTerrain::EnsureBuckets(uint32_t wanted) {
        if (wanted > bucketCapacity) {
            uint32_t size = std::max(bucketCapacity, 64u);
            while (size < wanted)
                size *= 2;
            Drop(*gpu, bucketBuffer);
            Drop(*gpu, counts);
            bucketBuffer = MakeBuffer(*gpu, uint64_t{size} * 8,
                                      conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst, 8,
                                      "terrain buckets");
            counts = MakeBuffer(*gpu, uint64_t{size} * 4 * 4,
                                conduit::buffer_usage::storage | conduit::buffer_usage::indirect |
                                    conduit::buffer_usage::copy_dst,
                                4, "terrain draw counts");
            if (!bucketBuffer || !counts)
                return false;
            bucketCapacity = size;
            layoutDirty = groupsDirty = true;
        }
        if (bucketNeed.size() < wanted) {
            bucketNeed.resize(wanted, 0);
            bucketBase.resize(wanted, 0);
            bucketCap.resize(wanted, 0);
            layoutDirty = true;
        }
        return true;
    }

    bool GpuTerrain::EnsureCaveCapacity(uint32_t wanted) {
        if (wanted <= caveCapacity)
            return true;
        uint32_t size = std::max(caveCapacity, 4096u);
        while (size < wanted)
            size *= 2;
        Drop(*gpu, caveBuffer);
        caveBuffer = MakeBuffer(*gpu, uint64_t{size} * 4,
                                conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst, 4, "terrain caves");
        if (!caveBuffer)
            return false;
        caveCapacity = size;
        caveBits.resize(size, ~0u);
        caveUploaded.clear();
        caveBuilt = ~0ull;
        groupsDirty = true;
        return true;
    }

    bool GpuTerrain::EnsureHiz(uint32_t w, uint32_t h, bool packed) {
        if (!w || !h) return false;
        if (w == hizW && h == hizH && hiz && hizPacked == packed)
            return true;
        uint32_t lw = (w - 1) / 2 + 1, lh = (h - 1) / 2 + 1, levels = 0;
        uint64_t total = 0;
        std::array<uint32_t, 16> offsets{};
        while (levels < offsets.size()) {
            if (total > UINT32_MAX) return false;
            offsets[levels++] = static_cast<uint32_t>(total);
            const uint32_t row = packed ? (lw - 1) / 2 + 1 : lw;
            total += uint64_t{row} * lh;
            if (lw == 1 && lh == 1) break;
            lw = (lw - 1) / 2 + 1;
            lh = (lh - 1) / 2 + 1;
        }
        if (total > UINT32_MAX || total * 4 > gpu->Caps().limits.max_buffer_size) return false;
        if (!hiz || total > hizWords) {
            auto next = MakeBuffer(*gpu, total * 4, conduit::buffer_usage::storage, 4, "depth pyramid");
            if (!next) return false;
            Drop(*gpu, hiz);
            hiz = next;
            hizWords = static_cast<uint32_t>(total);
            groupsDirty = true;
        }
        hizW = w;
        hizH = h;
        hizLevels = levels;
        hizOffsets = offsets;
        hizPacked = packed;
        return true;
    }

    void GpuTerrain::RebuildGroups() {
        conduit::device& dev = gpu->Dev();
        if (!hiz && !EnsureHiz(2, 2)) {
            for (auto& group : groups) { dev.destroy(group); group = {}; }
            return;
        }
        for (size_t i = 0; i < groups.size(); i++) {
            dev.destroy(groups[i]);
            const conduit::bind_group_entry entries[] = {
                {0, 0, {recordBuffer, 0, 0}, {}, {}},  {1, 0, {bucketBuffer, 0, 0}, {}, {}},
                {2, 0, {caveBuffer, 0, 0}, {}, {}},    {3, 0, {visibility, 0, 0}, {}, {}},
                {4, 0, {commandsEarly, 0, 0}, {}, {}}, {5, 0, {commandsLate, 0, 0}, {}, {}},
                {6, 0, {counts, 0, 0}, {}, {}},        {7, 0, {hiz, 0, 0}, {}, {}},
                {8, 0, {paramBuffers[i], 0, sizeof(Params)}, {}, {}},
                {9, 0, {chunkTable, 0, 0}, {}, {}},
                {10, 0, {commandsShadow, 0, 0}, {}, {}},
            };
            conduit::bind_group_desc bg;
            bg.layout = cullLayout;
            bg.entries = entries;
            bg.name = "terrain cull group";
            groups[i] = dev.create_bind_group(bg);
        }
        groupsDirty = false;
    }

    uint32_t GpuTerrain::AllocBlock(uint32_t size) {
        return recordArena.Allocate(size);
    }

    void GpuTerrain::FreeBlock(uint32_t start, uint32_t size) {
        for (uint32_t i = start; i < start + size; i++) {
            const Record& r = mirror[i];
            if (r.bucket != ~0u && r.bucket < bucketNeed.size())
                bucketNeed[r.bucket] -= MaxRuns(r);
            mirror[i] = Record{};
            mirror[i].bucket = ~0u;
        }
        dirtyRanges.push_back({start, size});
        recordArena.Free(start, size);
    }

    void GpuTerrain::BuildRecords(const ChunkMeshStore::Chunk& g, bool lod, uint32_t caveSlot,
                                  std::vector<Record>& out) const {
        out.clear();
        if (g.page < 0)
            return;
        const float s = static_cast<float>(g.size);
        const float x0 = static_cast<float>(g.cx) * s, z0 = static_cast<float>(g.cz) * s;
        for (const ChunkMeshStore::Section& sec : g.sections) {
            const size_t head = out.size();
            for (size_t li = 0; li < kLayers.size(); li++) {
                const RenderLayer layer = kLayers[li];
                const size_t slot = static_cast<size_t>(layer);
                const int split = SplitSlot(layer);
                if (!g.layerCount[slot] || !sec.count[slot])
                    continue;
                Record r{};
                r.minX = x0;
                r.minY = sec.minY;
                r.minZ = z0;
                r.maxX = x0 + s;
                r.maxY = sec.maxY;
                r.maxZ = z0 + s;
                r.first = g.iOff[slot] + sec.start[slot];
                r.bucket = static_cast<uint32_t>(g.page) * static_cast<uint32_t>(kLayers.size()) +
                           static_cast<uint32_t>(li);
                bool faced = false;
                if (split >= 0 && sec.split) {
                    uint32_t sum = 0;
                    for (uint32_t n : sec.faces[static_cast<size_t>(split)])
                        sum += n;
                    if (sum == sec.count[slot]) {
                        for (int k = 0; k < kFaceGroups; k++)
                            r.faces[k] = sec.faces[static_cast<size_t>(split)][static_cast<size_t>(k)];
                        faced = true;
                    }
                }
                if (!faced)
                    r.faces[kOtherGroup] = sec.count[slot];
                r.flags = TerrainFaceSummary(std::span<const uint32_t, 7>(r.faces), lod);
                r.chunkX = g.cx;
                r.chunkZ = g.cz;
                r.caveSlot = caveSlot;
                r.caveBit = 255u;
                if (!lod && !g.conn.empty()) {
                    const int bit = sec.sy - g.visMin;
                    if (bit >= 0 && bit < 32)
                        r.caveBit = static_cast<uint32_t>(bit);
                }
                out.push_back(r);
            }
            if (out.size() != head)
                out[head].caveBit |= static_cast<uint32_t>(out.size() - head) << 8u;
        }
    }

    void GpuTerrain::Release(const Key& key) {
        const auto it = entries.find(key);
        if (it == entries.end())
            return;
        if (it->second.size)
            FreeBlock(it->second.start, it->second.size);
        if (it->second.caveSlot != ~0u) {
            caveBits[it->second.caveSlot] = ~0u;
            caveFree.push_back(it->second.caveSlot);
        }
        entries.erase(it);
        chunkTableDirty = true;
    }

    void GpuTerrain::Place(const Key& key, const ChunkMeshStore::Chunk& g) {
        static thread_local std::vector<Record> built;
        uint32_t caveSlot = ~0u;
        if (!key.lod) {
            if (!caveFree.empty()) {
                caveSlot = caveFree.back();
                caveFree.pop_back();
            } else {
                caveSlot = caveHigh++;
            }
            if (!EnsureCaveCapacity(caveHigh)) { ready = false; return; }
            caveBuilt = ~0ull;
        }
        BuildRecords(g, key.lod, caveSlot, built);
        Entry e;
        e.caveSlot = caveSlot;
        e.size = static_cast<uint32_t>(built.size());
        if (e.size) {
            e.start = AllocBlock(e.size);
            if (!EnsureRecordCapacity(RecordCount())) { ready = false; return; }
            const uint32_t buckets = static_cast<uint32_t>(meshes->Pages() * kLayers.size());
            if (!EnsureBuckets(buckets)) { ready = false; return; }
            for (uint32_t i = 0; i < e.size; i++) {
                mirror[e.start + i] = built[i];
                const uint32_t b = built[i].bucket;
                if (b >= bucketNeed.size() && !EnsureBuckets(b + 1)) { ready = false; return; }
                bucketNeed[b] += MaxRuns(built[i]);
                if (bucketNeed[b] > bucketCap[b])
                    layoutDirty = true;
            }
            dirtyRanges.push_back({e.start, e.size});
            stats.uploadedRecords += e.size;
        }
        stats.rebuiltChunks++;
        entries[key] = e;
        chunkTableDirty = true;
    }

    void GpuTerrain::FullResync() {
        for (auto& [key, e] : entries)
            if (e.size)
                for (uint32_t i = e.start; i < e.start + e.size; i++)
                    mirror[i] = Record{}, mirror[i].bucket = ~0u;
        entries.clear();
        caveFree.clear();
        caveHigh = 0;
        std::ranges::fill(caveBits, ~0u);
        std::ranges::fill(bucketNeed, 0u);
        if (RecordCount())
            dirtyRanges.push_back({0, RecordCount()});
        recordArena.Reset();
        for (const auto& [key, g] : meshes->ChunkMap()) {
            Place({key, false}, g);
            if (!ready) return;
        }
        for (const auto& [key, g] : meshes->LodMap()) {
            Place({key, true}, g);
            if (!ready) return;
        }
        caveBuilt = ~0ull;
        layoutDirty = true;
        const std::vector<uint32_t> zeros(recordCapacity, 0u);
        gpu->WriteBuffer(visibility, conduit::state::shader_write, 0, zeros.data(), zeros.size() * 4);
    }

    void GpuTerrain::SyncChunks() {
        bool cleared = false;
        meshes->TakeChanges(changes, cleared);
        if (cleared || resync) {
            resync = false;
            changes.clear();
            FullResync();
            return;
        }
        if (changes.empty())
            return;
        static thread_local std::unordered_set<Key, KeyHash> seen;
        seen.clear();
        seen.reserve(changes.size());
        static thread_local std::vector<std::pair<uint32_t, uint32_t>> fresh;
        fresh.clear();
        for (const ChunkMeshStore::Change& c : changes) {
            const Key key{c.key, c.lod};
            if (!seen.insert(key).second)
                continue;
            Release(key);
            const auto& map = c.lod ? meshes->LodMap() : meshes->ChunkMap();
            const auto it = map.find(c.key);
            if (it == map.end() || it->second.page < 0)
                continue;
            Place(key, it->second);
            const auto placed = entries.find(key);
            if (!ready) { changes.clear(); return; }
            if (placed != entries.end() && placed->second.size)
                fresh.emplace_back(placed->second.start, placed->second.start + placed->second.size);
        }
        changes.clear();
        if (!fresh.empty()) {
            std::ranges::sort(fresh);
            static const uint32_t zero[256] = {};
            size_t i = 0;
            while (i < fresh.size()) {
                uint32_t from = fresh[i].first, to = fresh[i++].second;
                while (i < fresh.size() && fresh[i].first <= to) to = std::max(to, fresh[i++].second);
                while (from < to) {
                    const uint32_t n = std::min(to - from, 256u);
                    gpu->WriteBuffer(visibility, conduit::state::shader_write, uint64_t{from} * 4, zero, uint64_t{n} * 4);
                    from += n;
                }
            }
        }
    }

    void GpuTerrain::Layout() {
        const uint32_t buckets = static_cast<uint32_t>(meshes->Pages() * kLayers.size());
        if (!EnsureBuckets(std::max<uint32_t>(buckets, static_cast<uint32_t>(bucketNeed.size())))) { ready = false; return; }
        bucketCount = static_cast<uint32_t>(bucketNeed.size());
        // Early indirect commands have two bounded regions. Keep shader word
        // addressing within uint32 and honor the largest native buffer size.
        const uint64_t capacityLimit = std::min<uint64_t>(UINT32_MAX / 10u,
            gpu->Caps().limits.max_buffer_size / (2u * kCommandBytes));
        uint64_t total = 0;
        for (uint32_t b = 0; b < bucketCount; b++) {
            const uint64_t need = bucketNeed[b];
            if (need > bucketCap[b] || bucketCap[b] > 4 * std::max<uint64_t>(need, 256)) {
                const uint64_t desired = need ? std::bit_ceil(need + need / 4 + 64) : 0;
                if (desired > capacityLimit) { ready = false; return; }
                bucketCap[b] = static_cast<uint32_t>(desired);
            }
            if (bucketCap[b] > capacityLimit - total) { ready = false; return; }
            bucketBase[b] = static_cast<uint32_t>(total);
            total += bucketCap[b];
        }
        if (total > commandCapacity) {
            const uint64_t size = std::min(capacityLimit, std::bit_ceil(std::max<uint64_t>(total, 4096)));
            Drop(*gpu, commandsEarly);
            Drop(*gpu, commandsLate);
            Drop(*gpu, commandsShadow);
            const auto usage = conduit::buffer_usage::storage | conduit::buffer_usage::indirect;
            commandsEarly = MakeBuffer(*gpu, uint64_t{size} * 2u * kCommandBytes, usage, 4, "terrain draws early/near");
            commandsLate = MakeBuffer(*gpu, uint64_t{size} * kCommandBytes, usage, 4, "terrain draws late");
            commandsShadow = MakeBuffer(*gpu, uint64_t{size} * kCommandBytes, usage, 4, "terrain shadow casters");
            if (!commandsEarly || !commandsLate || !commandsShadow) { ready = false; return; }
            commandCapacity = static_cast<uint32_t>(size);
            groupsDirty = true;
        }
        std::vector<uint32_t> table(static_cast<size_t>(bucketCount) * 2);
        for (uint32_t b = 0; b < bucketCount; b++) {
            table[b * 2] = bucketBase[b];
            table[b * 2 + 1] = bucketCap[b];
        }
        gpu->WriteBuffer(bucketBuffer, conduit::state::shader_read_other, 0, table.data(), table.size() * 4);
        layoutDirty = false;
    }

    void GpuTerrain::UploadRange(uint32_t first, uint32_t count) {
        if (!count || first >= RecordCount())
            return;
        count = std::min(count, RecordCount() - first);
        gpu->WriteBuffer(recordBuffer, conduit::state::shader_read_other, uint64_t{first} * sizeof(Record),
                         mirror.data() + first, uint64_t{count} * sizeof(Record));
    }

    void GpuTerrain::UploadCave() {
        if (caveHigh == 0)
            return;
        for (const auto& [key, e] : entries) {
            if (key.lod || e.caveSlot == ~0u)
                continue;
            const auto it = meshes->ChunkMap().find(key.key);
            caveBits[e.caveSlot] = it == meshes->ChunkMap().end() ? ~0u : it->second.secVis;
        }
        const std::span<const uint32_t> current(caveBits.data(), caveHigh);
        submission::DirtySpans(current, std::span<const uint32_t>(caveUploaded), 16, [&](size_t first, size_t count) {
            gpu->WriteBuffer(caveBuffer, conduit::state::shader_read_other, uint64_t{first} * 4,
                             current.data() + first, uint64_t{count} * 4);
        });
        caveUploaded.assign(current.begin(), current.end());
    }

    void GpuTerrain::TryWorkGraph() {
        static const bool wanted = PERLIN_ENV("PERLIN_WORK_GRAPHS") != nullptr;
        if (!wanted)
            return;
        const auto say = [](const char* what) { std::fprintf(stderr, "[workgraph] %s\n", what); };
        if (gpu->Api() != conduit::api::d3d12)
            return say("off: work graphs need the Direct3D 12 renderer");
        if (!gpu->Caps().features.work_graphs)
            return say("off: this gpu or driver has no work graphs tier 1.0 (shader model 6.8)");
        if (!kTerrainGraphDxilSize)
            return say("off: this build has no work graph shader (dxc was not available for d3d12)");
        conduit::work_graph_desc wd;
        wd.library = std::span<const uint8_t>(kTerrainGraphDxil, kTerrainGraphDxilSize);
        wd.program = "terrain_cull_graph";
        wd.layout = cullPipelineLayout;
        wd.name = "terrain cull graph";
        graphPipeline = gpu->Dev().create_work_graph(wd);
        say(graphPipeline ? "on: the early terrain cull runs as a work graph (chunks -> sections)"
                          : "off: creating the work graph failed, see the conduit error above");
    }

    bool GpuTerrain::UploadChunkTable() {
        static thread_local std::vector<ChunkRow> rows;
        rows.clear();
        rows.reserve(entries.size());
        uint32_t shared = 0;
        for (const auto& [key, e] : entries) {
            if (!e.size)
                continue;
            ChunkRow row{};
            row.start = e.start;
            row.count = e.size;
            const Record& first = mirror[e.start];
            row.chunkX = first.chunkX;
            row.chunkZ = first.chunkZ;
            row.flags = key.lod ? kFlagLod : 0u;
            row.pad = first.caveSlot;
            row.minX = first.minX;
            row.minZ = first.minZ;
            row.maxX = first.maxX;
            row.maxZ = first.maxZ;
            row.minY = first.minY;
            row.maxY = first.maxY;
            for (uint32_t i = e.start; i < e.start + e.size; i++) {
                row.minY = std::min(row.minY, mirror[i].minY);
                row.maxY = std::max(row.maxY, mirror[i].maxY);
                const uint32_t layers = mirror[i].SectionLayers();
                if (layers > 1u) {
                    row.flags |= kRowSharedLayers;
                    shared += layers - 1u;
                }
            }
            rows.push_back(row);
        }
        // Keep adjacent record ranges adjacent in the dispatch and avoid
        // re-uploading unchanged table rows after small streaming updates.
        std::ranges::sort(rows, {}, &ChunkRow::start);
        if (rows.size() > chunkTableCapacity) {
            uint32_t size = chunkTableCapacity;
            while (size < rows.size()) {
                if (size > UINT32_MAX / 2) { chunkRows = 0; return false; }
                size *= 2;
            }
            auto next = MakeBuffer(*gpu, uint64_t{size} * sizeof(ChunkRow),
                                   conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst,
                                   sizeof(ChunkRow), "terrain chunk table");
            if (!next) { chunkRows = 0; return false; }
            Drop(*gpu, chunkTable);
            chunkTable = next;
            chunkTableCapacity = size;
            chunkRowsMirror.clear();
            groupsDirty = true;
        }
        chunkRows = static_cast<uint32_t>(rows.size());
        sharedLayerRecords = shared;
        submission::DirtySpans(std::span<const ChunkRow>(rows), std::span<const ChunkRow>(chunkRowsMirror), 4,
            [&](size_t first, size_t count) {
                gpu->WriteBuffer(chunkTable, conduit::state::shader_read_other, first * sizeof(ChunkRow),
                                 rows.data() + first, count * sizeof(ChunkRow));
            });
        chunkRowsMirror.assign(rows.begin(), rows.end());
        chunkTableDirty = false;
        return true;
    }

    bool GpuTerrain::Prepare(const FrameInput& in) {
        prepared = false;
        occluding = false;
        nearFirst = groupedCull = false;
        shadowPending = false;
        reusedEarly = earlyRecorded = false;
        if (!ready)
            return false;
        const auto api = gpu->Api();
        // Native Vulkan and DX12 support signed baseVertex in indirect draws.
        // The null backend uses the same layout for integration tests.
        localIndices = (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none)
                       && !meshes->Empty() && meshes->EnsureLocalPattern();
        stats.uploadedRecords = stats.rebuiltChunks = stats.hizDispatches = stats.groupedShadowRows =
            stats.occlusionProbes = stats.paramUploads = 0;
        if (resync || layoutDirty || groupsDirty || currentCull.meshEpoch != meshes->MeshEpoch()) cacheValid = false;
        SyncChunks();
        if (!ready)
            return false;
        if (RecordCount() > recordCapacity && !EnsureRecordCapacity(RecordCount())) { ready = false; return false; }
        if (RecordCount() > 65536) {
            const uint64_t freeRecords = recordArena.FreeCount();
            if (freeRecords * 2 > RecordCount()) {
                resync = true;
                cacheValid = false;
                SyncChunks();
                if (!ready) return false;
            }
        }
        if (!dirtyRanges.empty()) {
            std::ranges::sort(dirtyRanges);
            uint32_t from = dirtyRanges[0].first, to = from + dirtyRanges[0].second;
            for (size_t i = 1; i < dirtyRanges.size(); i++) {
                const uint32_t a = dirtyRanges[i].first, b = a + dirtyRanges[i].second;
                if (a <= to + 64) {
                    to = std::max(to, b);
                    continue;
                }
                UploadRange(from, to - from);
                from = a;
                to = b;
            }
            UploadRange(from, to - from);
            dirtyRanges.clear();
        }
        // Avoid allocating oversized command buffers for counts the backend cannot consume.
        const uint32_t hardwareLimit = gpu->Caps().limits.max_indirect_draw_count;
        if (std::ranges::any_of(bucketNeed, [&](uint32_t n) { return n > hardwareLimit; })) return false;
        if (layoutDirty || static_cast<uint32_t>(meshes->Pages() * kLayers.size()) > bucketCount)
            Layout();
        if (!ready || !commandsEarly || !commandsLate || !commandsShadow) return false;
        // Counted draws cannot be split blindly: their count is a single GPU value.
        // Fall back to CPU selection rather than clamp away visible geometry.
        const uint32_t limit = hardwareLimit;
        for (uint32_t b = 0; b < bucketCount; ++b)
            if (!submission::CountFits(bucketNeed[b], bucketCap[b], limit)) return false;
        const bool wantGrouped = !graphPipeline &&
            (api == conduit::api::d3d12 || api == conduit::api::vulkan || api == conduit::api::none) &&
            GroupedCullWorthwhile(RecordCount(), LiveRecordCount(), static_cast<uint32_t>(entries.size()));
        if ((graphPipeline || wantGrouped) && chunkTableDirty)
            UploadChunkTable();
        groupedCull = wantGrouped && !chunkTableDirty && chunkRows && ChunkCullGroups(chunkRows) <= 65535;
        if (in.caveCulling && caveBuilt != meshes->CaveEpoch()) {
            UploadCave();
            caveBuilt = meshes->CaveEpoch();
        }
        // Estimate visible work, not the entire resident terrain (which may
        // mostly be behind the camera). Amortize the CPU probe across frames.
        if (in.adaptiveOcclusion && in.occlusion) {
            if (!occlusionProbeFrames) {
                OcclusionProbeKey key{};
                std::memcpy(key.planes.data(), in.frustum.planes, sizeof(in.frustum.planes));
                std::copy_n(in.camera, 3, key.camera.begin());
                key.meshEpoch = meshes->MeshEpoch();
                key.caveEpoch = in.caveCulling ? meshes->CaveEpoch() : 0;
                key.radius = in.cullRadius;
                key.cave = in.caveCulling;
                key.faces = in.faceCull;
                if (!probeValid || key != lastProbe) {
                    candidateIndices = RunReference(in, in.faceCull).indices;
                    ++stats.occlusionProbes;
                    lastProbe = key;
                    probeValid = true;
                }
                occlusionProbeFrames = 31;
            } else --occlusionProbeFrames;
        } else {
            occlusionProbeFrames = 0;
            probeValid = false;
        }
        const bool worthwhile = !in.adaptiveOcclusion || TerrainOcclusionWorthwhile(true, occlusionActive,
            candidateIndices, in.depthWidth, in.depthHeight);
        const bool compact = in.compactOcclusion && (api == conduit::api::d3d12 || api == conduit::api::vulkan ||
                                                      api == conduit::api::none);
        occluding = in.occlusion && worthwhile && in.depthWidth >= 8 && in.depthHeight >= 8 &&
                    (EnsureHiz(in.depthWidth, in.depthHeight, compact) ||
                     (compact && EnsureHiz(in.depthWidth, in.depthHeight, false)));
        if (in.adaptiveOcclusion && in.occlusion && (!occlusionReported || occluding != occlusionActive)) {
            Log("render", "adaptive occlusion {} ({} candidate indices, {}x{} depth)",
                occluding ? "active" : "inactive", candidateIndices, in.depthWidth, in.depthHeight);
            occlusionReported = true;
        }
        occlusionActive = occluding;
        // One extra counted draw per occupied solid page is worthwhile only
        // once there are enough records to create significant depth overdraw.
        nearFirst = RecordCount() >= 512 && (api == conduit::api::d3d12 || api == conduit::api::vulkan ||
                                       api == conduit::api::none);
        if (groupsDirty)
            RebuildGroups();
        frameSlot = gpu->FrameSlot();
        if (frameSlot >= groups.size() || !groups[frameSlot])
            return false;

        Params p{};
        std::memcpy(p.planes, in.frustum.planes, sizeof(p.planes));
        p.camera[0] = in.camera[0];
        p.camera[1] = in.camera[1];
        p.camera[2] = in.camera[2];
        p.camera[3] = kFaceMargin;
        for (int row = 0; row < 4; row++)
            for (int col = 0; col < 4; col++)
                p.clipRow[row][col] = in.clipFromWorld[col][row];
        p.recordCount = RecordCount();
        p.cullRadius = in.cullRadius;
        p.cameraChunkX = static_cast<int32_t>(std::floor(in.camera[0] / 16.0f));
        p.cameraChunkZ = static_cast<int32_t>(std::floor(in.camera[2] / 16.0f));
        p.hizLevels = hizLevels;
        p.depthWidth = in.depthWidth;
        p.depthHeight = in.depthHeight;
        p.options = (in.faceCull ? kOptFaces : 0u) | (in.caveCulling ? kOptCave : 0u) |
                    (occluding ? kOptHiz : 0u) | (localIndices ? kOptLocalIndices : 0u) |
                    (nearFirst ? kOptNearFirst : 0u) | (occluding && hizPacked ? 32u : 0u);
        std::memcpy(p.hizOffsets, hizOffsets.data(), sizeof(p.hizOffsets));
        static_assert(sizeof(p) == sizeof(currentCull.params));
        std::memcpy(currentCull.params.data(), &p, sizeof(p));
        currentCull.meshEpoch = meshes->MeshEpoch();
        currentCull.caveEpoch = meshes->CaveEpoch();
        currentCull.commands = commandsEarly;
        currentCull.count = counts;
        currentCull.buckets = bucketCount;
        // Reuse the slot's immutable contents when nothing changed. Never
        // read the potentially write-combined mapped GPU upload memory.
        ParamSnapshot& snapshot = paramSnapshots[frameSlot];
        if (!snapshot.valid || snapshot.bytes != currentCull.params) {
            std::memcpy(paramMaps[frameSlot], &p, sizeof(p));
            gpu->Dev().flush(paramBuffers[frameSlot], 0, sizeof(p));
            snapshot.bytes = currentCull.params;
            snapshot.valid = true;
            ++stats.paramUploads;
        }
        depthW = in.depthWidth;
        depthH = in.depthHeight;

        stats.records = RecordCount();
        stats.liveChunks = static_cast<uint32_t>(entries.size());
        stats.recordCapacity = recordCapacity;
        stats.buckets = bucketCount;
        stats.commandCapacity = commandCapacity;
        stats.occlusion = occluding;
        prepared = RecordCount() > 0 && bucketCount > 0;
        return prepared;
    }

    bool GpuTerrain::TryRecordEarlyAsync() {
        if (!prepared || (cacheValid && !occluding && !shadowPending && currentCull == cachedCull) ||
            graphPipeline || frameSlot >= paramBuffers.size()) return false;
        // Include every storage resource bound to the cull shader, even those
        // only used by the later occlusion or shadow phases. The frame chain
        // orders early compute after the previous graphics/late cull and before
        // the current indirect consumers. Never duplicate visibility history.
        const std::array resources{recordBuffer, bucketBuffer, caveBuffer, visibility,
            commandsEarly, commandsLate, counts, hiz, paramBuffers[frameSlot], chunkTable, commandsShadow};
        auto* list = gpu->AcquireTerrainCompute(resources, RecordCount());
        if (!list) return false;
        RecordEarly(*list);
        return gpu->SubmitTerrainCompute(*list);
    }

    void GpuTerrain::RecordEarly(conduit::command_list& list) {
        if (!prepared)
            return;
        const bool reuseCamera = cacheValid && !occluding && currentCull == cachedCull;
        reusedEarly = reuseCamera;
        if (reuseCamera && !shadowPending) return;
        cacheValid = false;
        earlyRecorded = !reuseCamera;
        list.begin_debug_label("terrain cull", 0xFF40C040u);
        const conduit::buffer_barrier toClear[] = {
            {counts, conduit::state::indirect_argument, conduit::state::copy_dst},
            {commandsEarly, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsLate, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsShadow, conduit::state::indirect_argument, conduit::state::shader_write},
        };
        list.barrier({}, toClear);
        // Shadow draws own only counter plane 2. Preserve the camera's
        // early/late/near commands and counts when its inputs are unchanged.
        const uint64_t counterPlaneBytes = uint64_t{bucketCount} * 4;
        if (reuseCamera) list.fill_buffer(counts, 2 * counterPlaneBytes, counterPlaneBytes, 0);
        else {
            // Always clear the camera's early counters. Only extend through
            // the last stream this frame may consume; a single contiguous
            // fill avoids extra backend copy commands.
            const uint32_t planes = nearFirst ? 4u : shadowPending ? 3u : occluding ? 2u : 1u;
            list.fill_buffer(counts, 0, planes * counterPlaneBytes, 0);
        }
        const conduit::buffer_barrier toWrite[] = {
            {counts, conduit::state::copy_dst, conduit::state::shader_write},
        };
        list.barrier({}, toWrite);
        if (!reuseCamera) {
            list.uav_barrier(visibility);
            CullPush push{groupedCull ? (occluding ? 5u : 4u) : (occluding ? 1u : 0u),
                          bucketCount, 0u, chunkRows};
            push.pad0 = commandCapacity;
            if (graphPipeline && chunkRows) {
                struct {
                    uint32_t grid, chunkCount;
                } entry{(chunkRows + 63) / 64, chunkRows};
                list.set_pipeline(graphPipeline);
                list.set_bind_group(0, groups[frameSlot]);
                list.push_constants(&push, sizeof push);
                list.dispatch_graph(&entry, 1, sizeof entry);
            } else {
                list.set_pipeline(cullPipeline);
                list.set_bind_group(0, groups[frameSlot]);
                list.push_constants(&push, sizeof push);
                list.dispatch(groupedCull ? ChunkCullGroups(chunkRows) : (RecordCount() + 63) / 64, 1, 1);
            }
        }
        if (shadowPending && shadowEnd > shadowFirst) {
            CullPush shadowPush{3u, bucketCount, 0u, chunkRows};
            shadowPush.sliceFirst = shadowFirst;
            shadowPush.sliceEnd = shadowEnd;
            std::memcpy(shadowPush.planes, shadowPlanes, sizeof(shadowPlanes));
            uint32_t dispatchGroups = (shadowEnd - shadowFirst + 63) / 64;
            if (groupedCull) {
                const auto range = TerrainShadowRows(std::span<const ChunkRow>(chunkRowsMirror), shadowFirst, shadowEnd);
                // Only pay a grouped barrier when a reasonably populated
                // slice can benefit. The original slice limits still apply.
                const uint32_t rows = range.end - range.first;
                if (rows >= 8 && ChunkCullGroups(rows) <= 65535 &&
                    uint64_t{shadowEnd - shadowFirst} >= uint64_t{rows} * 4) {
                    shadowPush.mode = 7u;
                    shadowPush.pad1 = range.first;
                    shadowPush.chunkCount = range.end;
                    dispatchGroups = ChunkCullGroups(rows);
                    stats.groupedShadowRows = rows;
                }
            }
            list.set_pipeline(cullPipeline);
            list.set_bind_group(0, groups[frameSlot]);
            list.push_constants(&shadowPush, sizeof shadowPush);
            list.dispatch(dispatchGroups, 1, 1);
        }
        const conduit::buffer_barrier toDraw[] = {
            {counts, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsEarly, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsShadow, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsLate, conduit::state::shader_write, conduit::state::indirect_argument},
        };
        list.barrier({}, std::span(toDraw, occluding ? 3u : 4u));
        list.end_debug_label();
    }

    void GpuTerrain::CommitFrame() {
        // Called only after the final graphics submission. Indirect buffers
        // stay in indirect_argument state. Shadow culling uses a separate
        // counter plane and cannot invalidate the camera draw stream.
        cacheValid = prepared && !occluding && (earlyRecorded || reusedEarly);
        if (cacheValid) cachedCull = currentCull;
    }

    void GpuTerrain::RecordLate(conduit::command_list& list, conduit::texture_handle depth) {
        if (!prepared || !occluding)
            return;
        list.begin_debug_label("terrain occlusion", 0xFF4080C0u);
        bool built = false;
        if (depth) {
            gpu->Transition(list, depth, conduit::state::depth_read_sampled);
            conduit::bind_group_entry entries[2] = {};
            entries[0].binding = 0;
            entries[0].texture.texture = depth;
            entries[1].binding = 1;
            entries[1].buffer = {hiz, 0, 0};
            conduit::bind_group_desc bg;
            bg.layout = hizLayout;
            bg.entries = entries;
            bg.per_frame = true;
            bg.name = "depth pyramid group";
            const conduit::bind_group_handle group = gpu->Dev().create_bind_group(bg);
            if (group) {
                list.set_pipeline(hizPipeline);
                list.set_bind_group(0, group);
                uint32_t sw = depthW, sh = depthH;
                for (uint32_t level = 0; level < hizLevels;) {
                    const uint32_t dw = std::max(1u, (sw + 1) / 2), dh = std::max(1u, (sh + 1) / 2);
                    const uint32_t batch = std::min(4u, hizLevels - level);
                    HizPush push{sw, sh, dw, dh, level ? hizOffsets[level - 1] : 0u,
                                 level == 0 ? 1u : 0u, batch, hizPacked ? 1u : 0u, {}};
                    std::copy_n(hizOffsets.data() + level, batch, push.dstOffsets);
                    list.push_constants(&push, sizeof push);
                    list.dispatch(hizPacked ? (dw + 15) / 16 : (dw + 7) / 8, (dh + 7) / 8, 1);
                    ++stats.hizDispatches;
                    list.uav_barrier(hiz);
                    sw = ((sw - 1) >> batch) + 1;
                    sh = ((sh - 1) >> batch) + 1;
                    level += batch;
                }
                built = true;
            }
        }
        const conduit::buffer_barrier toWrite[] = {
            {counts, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsEarly, conduit::state::indirect_argument, conduit::state::shader_write},
            {commandsShadow, conduit::state::indirect_argument, conduit::state::shader_write},
        };
        // The same shader binds all output UAVs, even when late mode selects
        // only commandsLate. Keep DX12's descriptor states valid; restore the
        // early/shadow streams after the dispatch for subsequent consumers.
        const bool dx12 = gpu->Api() == conduit::api::d3d12;
        list.barrier({}, std::span(toWrite, dx12 ? 3u : 1u));
        list.uav_barrier(visibility);
        list.set_pipeline(cullPipeline);
        list.set_bind_group(0, groups[frameSlot]);
        CullPush push{groupedCull ? 6u : 2u, bucketCount, built ? 1u : 0u, chunkRows};
        // Work graphs do not mark all rejected records. Keep their original
        // late coarse test; the regular dispatch reuses its early classification.
        push.pad1 = (!graphPipeline || !chunkRows) ? 1u : 0u;
        list.push_constants(&push, sizeof push);
        list.dispatch(groupedCull ? ChunkCullGroups(chunkRows) : (RecordCount() + 63) / 64, 1, 1);
        const conduit::buffer_barrier toDraw[] = {
            {counts, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsLate, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsEarly, conduit::state::shader_write, conduit::state::indirect_argument},
            {commandsShadow, conduit::state::shader_write, conduit::state::indirect_argument},
        };
        list.barrier({}, std::span(toDraw, dx12 ? 4u : 2u));
        list.end_debug_label();
    }

    void GpuTerrain::CullShadows(const float planes[6][4], uint32_t slice, uint32_t slices) {
        if (!prepared || !slices)
            return;
        std::memcpy(shadowPlanes, planes, sizeof(shadowPlanes));
        // Freeze slice boundaries for the current build. Streaming may grow
        // or trim the record tail, but must not skip still-live indices when
        // the next slice starts. Include appended records in the final slice.
        if (slice == 0) shadowPartitionCount = RecordCount();
        shadowFirst = std::min(RecordCount(), static_cast<uint32_t>(uint64_t{shadowPartitionCount} * slice / slices));
        shadowEnd = slice + 1 == slices ? RecordCount() :
            std::min(RecordCount(), static_cast<uint32_t>(uint64_t{shadowPartitionCount} * (slice + 1) / slices));
        shadowPending = true;
    }

    void GpuTerrain::ShadowDraws(RenderLayer layer, std::vector<Draw>& out) const {
        out.clear();
        const int li = LayerSlot(layer);
        if (!prepared || !shadowPending || li < 0)
            return;
        for (uint32_t b = static_cast<uint32_t>(li); b < bucketCount; b += static_cast<uint32_t>(kLayers.size())) {
            if (!bucketCap[b] || !bucketNeed[b])
                continue;
            Draw d;
            d.page = b / static_cast<uint32_t>(kLayers.size());
            d.commandOffset = uint64_t{bucketBase[b]} * kCommandBytes;
            d.maxDraws = submission::DrawBound(bucketNeed[b], bucketCap[b]);
            d.countOffset = (uint64_t{bucketCount} * 2 + b) * 4;
            out.push_back(d);
        }
    }

    void GpuTerrain::Draws(RenderLayer layer, bool late, std::vector<Draw>& out) const {
        out.clear();
        const int li = LayerSlot(layer);
        if (!prepared || li < 0 || (late && !occluding))
            return;
        const auto append = [&](bool near) {
            for (uint32_t b = static_cast<uint32_t>(li); b < bucketCount; b += static_cast<uint32_t>(kLayers.size())) {
                if (!bucketCap[b] || !bucketNeed[b])
                    continue;
                Draw d;
                d.page = b / static_cast<uint32_t>(kLayers.size());
                d.commandOffset = (uint64_t{bucketBase[b]} + (near ? commandCapacity : 0u)) * kCommandBytes;
                d.maxDraws = submission::DrawBound(bucketNeed[b], bucketCap[b]);
                d.countOffset = (uint64_t{near ? 3u * bucketCount : late ? bucketCount : 0u} + b) * 4;
                out.push_back(d);
            }
        };
        // All near opaque pages precede all far pages. Cutout and late
        // streams retain their original ordering and counter layout.
        if (nearFirst && !late && layer == RenderLayer::Solid) append(true);
        append(false);
    }

    GpuTerrain::Reference GpuTerrain::RunReference(const FrameInput& in, bool faces) const {
        Reference out;
        std::vector<uint32_t> bySlot(caveHigh, ~0u);
        for (const auto& [key, e] : entries) {
            if (key.lod || e.caveSlot >= bySlot.size())
                continue;
            const auto c = meshes->ChunkMap().find(key.key);
            if (c != meshes->ChunkMap().end())
                bySlot[e.caveSlot] = c->second.secVis;
        }
        const int camX = static_cast<int>(std::floor(in.camera[0] / 16.0f));
        const int camZ = static_cast<int>(std::floor(in.camera[2] / 16.0f));
        for (uint32_t i = 0; i < RecordCount(); i++) {
            const Record& r = mirror[i];
            if (r.bucket == ~0u)
                continue;
            if (!(r.flags & kFlagLod) && in.cullRadius > 0) {
                if (!InJavaViewDistance(camX, camZ, r.chunkX, r.chunkZ, in.cullRadius))
                    continue;
            }
            if (in.caveCulling && r.caveSlot < bySlot.size() && r.CaveBit() < 32 && !(bySlot[r.caveSlot] & (1u << r.CaveBit())))
                continue;
            if (in.frustum.Test(r.minX, r.minY, r.minZ, r.maxX, r.maxY, r.maxZ) == Frustum::Result::Outside)
                continue;
            uint32_t first[4], count[4];
            const uint32_t mask = faces ? VisibleFaces(r, in.camera, kFaceMargin) : 0x7Fu;
            const uint32_t runs = Runs(r, mask, first, count);
            if (!runs)
                continue;
            out.sections++;
            for (uint32_t k = 0; k < runs; k++) {
                out.commands += localIndices ? LocalRunCount(count[k]) : 1;
                out.indices += count[k];
            }
        }
        return out;
    }
}
