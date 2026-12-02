#pragma once
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/renderer/gpu/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "client/systems/renderer/gpu/TerrainRecordArena.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace perlin::gpu {

    class GpuTerrain {
    public:
        static constexpr std::array<RenderLayer, 3> kLayers = {RenderLayer::Solid, RenderLayer::Cutout,
                                                               RenderLayer::CutoutCull};
        static int LayerSlot(RenderLayer layer);
        static bool Handles(RenderLayer layer) { return LayerSlot(layer) >= 0; }

        struct Record {
            float minX, minY, minZ;
            uint32_t first;
            float maxX, maxY, maxZ;
            uint32_t bucket;
            uint32_t faces[kFaceGroups];
            uint32_t flags;
            int32_t chunkX, chunkZ;
            uint32_t caveSlot, caveBit;
            // caveBit's low byte is the cave index; high bits encode the
            // contiguous layer count at each section's first record.
            uint32_t CaveBit() const { return caveBit & 255u; }
            uint32_t SectionLayers() const { return caveBit >> 8u; }
        };
        static_assert(sizeof(Record) == 80, "Record must match SectionRecord in terrain_cull.slang");

        struct ChunkRow {
            uint32_t start, count;
            int32_t chunkX, chunkZ;
            float minX, minY, minZ;
            uint32_t flags;
            float maxX, maxY, maxZ;
            uint32_t pad;
            bool operator==(const ChunkRow&) const = default;
        };
        static_assert(sizeof(ChunkRow) == 48, "ChunkRow must match both terrain shaders");

        struct FrameInput {
            Frustum frustum;
            glm::mat4 clipFromWorld{1.0f};
            float camera[3] = {};
            int cullRadius = 0;
            bool caveCulling = true;
            bool occlusion = false;
            bool faceCull = true;
            bool adaptiveOcclusion = false;
            bool compactOcclusion = false;
            uint32_t depthWidth = 0, depthHeight = 0;
        };

        struct Draw {
            uint32_t page;
            uint64_t commandOffset;
            uint32_t maxDraws;
            uint64_t countOffset;
        };

        struct Stats {
            uint32_t records = 0, liveChunks = 0, recordCapacity = 0, buckets = 0, commandCapacity = 0;
            uint32_t uploadedRecords = 0, rebuiltChunks = 0, hizDispatches = 0;
            uint32_t groupedShadowRows = 0, occlusionProbes = 0, paramUploads = 0;
            bool occlusion = false;
        };

        bool Init(Gpu& gpu, ChunkMeshStore& meshes);
        void Shutdown();
        bool Ready() const { return ready; }

        bool Prepare(const FrameInput& in);
        void RecordEarly(conduit::command_list& list);
        bool TryRecordEarlyAsync();
        void CommitFrame();
        bool ReusedEarly() const { return reusedEarly; }
        void RecordLate(conduit::command_list& list, conduit::texture_handle depth);
        bool Occluding() const { return occluding; }
        bool LocalIndices() const { return localIndices; }
        bool NearFirst() const { return nearFirst; }
        bool GroupedCull() const { return groupedCull; }
        uint32_t SharedLayerRecords() const { return groupedCull ? sharedLayerRecords : 0u; }
        bool CompactOcclusion() const { return occluding && hizPacked; }
        uint64_t HizBytes() const { return uint64_t{hizWords} * 4; }
        const std::vector<ChunkRow>& ChunkTable() const { return chunkRowsMirror; }
        bool UsingWorkGraph() const { return static_cast<bool>(graphPipeline); }

        void Draws(RenderLayer layer, bool late, std::vector<Draw>& out) const;

        void CullShadows(const float planes[6][4], uint32_t slice, uint32_t slices);
        bool ShadowsPending() const { return shadowPending; }
        void ShadowDraws(RenderLayer layer, std::vector<Draw>& out) const;
        conduit::buffer_handle ShadowCommands() const { return commandsShadow; }
        conduit::buffer_handle Commands(bool late) const { return late ? commandsLate : commandsEarly; }
        conduit::buffer_handle Counts() const { return counts; }
        const Stats& GetStats() const { return stats; }
        const Record* RecordData() const { return mirror.data(); }
        struct DebugView {
            const void* params = nullptr;
            std::vector<uint32_t> buckets;
            const std::vector<uint32_t>* caveBits = nullptr;
            uint32_t bucketCount = 0, commandCapacity = 0, hizLevels = 0;
            std::array<uint32_t, 16> hizOffsets{};
        };
        DebugView Debug() const {
            DebugView d;
            d.params = paramMaps.empty() ? nullptr : paramMaps[frameSlot];
            for (uint32_t b = 0; b < bucketCount; b++) {
                d.buckets.push_back(bucketBase[b]);
                d.buckets.push_back(bucketCap[b]);
            }
            d.caveBits = &caveBits;
            d.bucketCount = bucketCount;
            d.commandCapacity = commandCapacity;
            d.hizLevels = hizLevels;
            d.hizOffsets = hizOffsets;
            return d;
        }
        uint32_t RecordCount() const { return recordArena.HighWater(); }
        uint32_t LiveRecordCount() const { return RecordCount() - recordArena.FreeCount(); }

        struct Reference {
            uint64_t indices = 0;
            uint32_t commands = 0, sections = 0;
        };
        Reference RunReference(const FrameInput& in, bool faces) const;

        static uint32_t VisibleFaces(const Record& r, const float camera[3], float margin);
        static uint32_t Runs(const Record& r, uint32_t mask, uint32_t first[4], uint32_t count[4]);

    private:
        struct Entry {
            uint32_t start = 0, size = 0;
            uint32_t caveSlot = ~0u;
        };
        struct Key {
            int64_t key;
            bool lod;
            bool operator==(const Key& o) const { return key == o.key && lod == o.lod; }
        };
        struct KeyHash {
            size_t operator()(const Key& k) const {
                return std::hash<int64_t>()(k.key) ^ (k.lod ? 0x9e3779b97f4a7c15ull : 0);
            }
        };

        bool CreatePipelines();
        void TryWorkGraph();
        bool UploadChunkTable();
        bool EnsureRecordCapacity(uint32_t records);
        bool EnsureBuckets(uint32_t bucketCount);
        bool EnsureCaveCapacity(uint32_t slots);
        bool EnsureHiz(uint32_t w, uint32_t h, bool packed = false);
        void RebuildGroups();
        void SyncChunks();
        void BuildRecords(const ChunkMeshStore::Chunk& g, bool lod, uint32_t caveSlot, std::vector<Record>& out) const;
        uint32_t AllocBlock(uint32_t size);
        void FreeBlock(uint32_t start, uint32_t size);
        void Release(const Key& key);
        void Place(const Key& key, const ChunkMeshStore::Chunk& g);
        void UploadRange(uint32_t first, uint32_t count);
        void Layout();
        void UploadCave();
        void FullResync();

        Gpu* gpu = nullptr;
        ChunkMeshStore* meshes = nullptr;
        bool ready = false;

        conduit::shader_handle cullShader, hizShader;
        conduit::bind_layout_handle cullLayout, hizLayout;
        conduit::pipeline_layout_handle cullPipelineLayout, hizPipelineLayout;
        conduit::pipeline_handle cullPipeline, hizPipeline, graphPipeline;
        conduit::buffer_handle chunkTable;
        uint32_t chunkTableCapacity = 0, chunkRows = 0, sharedLayerRecords = 0;
        bool chunkTableDirty = true;
        std::vector<ChunkRow> chunkRowsMirror;

        conduit::buffer_handle recordBuffer, visibility, bucketBuffer, caveBuffer, commandsEarly, commandsLate, counts,
            hiz, commandsShadow;
        bool shadowPending = false;
        float shadowPlanes[6][4] = {};
        uint32_t shadowFirst = 0, shadowEnd = 0, shadowPartitionCount = 0;
        std::vector<conduit::buffer_handle> paramBuffers;
        std::vector<uint8_t*> paramMaps;
        struct ParamSnapshot {
            std::array<uint8_t, 272> bytes{};
            bool valid = false;
        };
        std::vector<ParamSnapshot> paramSnapshots;
        std::vector<conduit::bind_group_handle> groups;
        bool groupsDirty = true;

        uint32_t recordCapacity = 0, bucketCapacity = 0, caveCapacity = 0, commandCapacity = 0;
        uint32_t hizW = 0, hizH = 0, hizLevels = 0;
        std::array<uint32_t, 16> hizOffsets{};
        uint32_t hizWords = 0;
        bool hizPacked = false;

        std::vector<Record> mirror;
        TerrainRecordArena recordArena;
        std::unordered_map<Key, Entry, KeyHash> entries;
        std::vector<uint32_t> caveFree;
        uint32_t caveHigh = 0;
        std::vector<uint32_t> caveBits, caveUploaded;
        uint64_t caveBuilt = ~0ull;
        bool resync = true;
        std::vector<std::pair<uint32_t, uint32_t>> dirtyRanges;

        uint32_t bucketCount = 0;
        std::vector<uint32_t> bucketNeed, bucketBase, bucketCap;
        bool layoutDirty = true;

        bool prepared = false, occluding = false, localIndices = false, nearFirst = false, groupedCull = false;
        bool occlusionActive = false, occlusionReported = false;
        struct CullCacheKey {
            std::array<uint8_t, 272> params{};
            uint64_t meshEpoch = 0, caveEpoch = 0;
            conduit::buffer_handle commands, count;
            uint32_t buckets = 0;
            bool operator==(const CullCacheKey&) const = default;
        };
        CullCacheKey currentCull{}, cachedCull{};
        bool cacheValid = false, reusedEarly = false, earlyRecorded = false;
        struct OcclusionProbeKey {
            std::array<float, 24> planes{};
            std::array<float, 3> camera{};
            uint64_t meshEpoch = 0, caveEpoch = 0;
            int radius = 0;
            bool cave = false, faces = false;
            bool operator==(const OcclusionProbeKey&) const = default;
        };
        OcclusionProbeKey lastProbe{};
        bool probeValid = false;
        uint64_t candidateIndices = 0;
        uint32_t occlusionProbeFrames = 0;
        uint32_t frameSlot = 0;
        uint32_t depthW = 0, depthH = 0;
        std::vector<ChunkMeshStore::Change> changes;
        Stats stats;
    };
}
