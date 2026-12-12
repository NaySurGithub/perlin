#pragma once

#include <condition_variable>
#include <thread>
#include <tuple>
#include <unordered_map>
#include "world/level/Level.hpp"
#include "world/level/chunk/ChunkLoadOrder.hpp"
#include "protocol/Packets.hpp"
#include "util/ThreadPool.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perlin::bedrock {
    struct ChunkPipeline {
        struct DeferredChunkChanges {
            struct CellEdit {
                uint64_t revision = 0;
                uint16_t value = 0;
            };
            struct Section {
                std::unordered_map<uint16_t, CellEdit> cells;
                std::unordered_map<uint16_t, uint64_t> blockEntities;
            };
            Level::ChunkWriteTarget target;
            std::unordered_map<int, Section> sections;
        };
        struct ChunkLoadContext {
            ChunkLoadOrder::Ticket order;
            Level::ChunkWriteTarget target;
            std::shared_ptr<DeferredChunkChanges> changes;
        };
        struct PreparedSubChunk {
            int absY = 0;
            Chunk::PreparedSection storage;
        };
        std::thread thread;
        std::unique_ptr<ThreadPool> decodePool;
        std::mutex mutex;
        // Reset and final chunk/request/block-entity publication share this lock;
        // decoding and storage preparation never hold it.
        mutable std::mutex commitMutex;
        ChunkLoadOrder loadOrder;
        std::unordered_map<ChunkPos, std::weak_ptr<DeferredChunkChanges>, ChunkPosHash> changes;
        std::condition_variable cv;
        std::condition_variable completionCv;
        struct ChunkPacket {
            uint32_t id;
            std::vector<uint8_t> body;
            net::context::Settings codec;
            uint64_t generation = 0;
            uint64_t sequence = 0;
            uint64_t cancellation = 0;
        };
        std::deque<ChunkPacket> in;
        size_t queuedBytes = 0, activeBytes = 0, activeCount = 0;
        bool stop = false;
        bool busy = false;
        uint64_t submitted = 0, completed = 0, cancellation = 0;
        uint32_t barrierWaiters = 0;
        std::thread::id workerId;

        std::set<std::tuple<int, int, int, int>> requestedSlots;
        class NearestQueue {
        public:
            using Key = std::tuple<int, int, int, int>;
            NearestQueue() : set(Less{this}) {}
            NearestQueue(const NearestQueue&) = delete;
            NearestQueue& operator=(const NearestQueue&) = delete;
            NearestQueue& operator=(NearestQueue&&) {
                set.clear();
                return *this;
            }
            void SetCenter(int x, int z) {
                if (x == cx && z == cz)
                    return;
                std::vector<Key> all(set.begin(), set.end());
                set.clear();
                cx = x;
                cz = z;
                set.insert(all.begin(), all.end());
            }
            void push(const Key& k) {
                set.insert(k);
            }
            bool empty() const {
                return set.empty();
            }
            size_t size() const {
                return set.size();
            }
            Key front() const {
                return *set.begin();
            }
            void pop() {
                set.erase(set.begin());
            }
            template <class Pred> void EraseIf(Pred&& pred) {
                std::erase_if(set, pred);
            }

        private:
            struct Less {
                const NearestQueue* q;
                bool operator()(const Key& a, const Key& b) const {
                    const auto d = [this](const Key& k) {
                        const long long dx = std::get<1>(k) - q->cx, dz = std::get<3>(k) - q->cz;
                        return dx * dx + dz * dz;
                    };
                    const long long da = d(a), db = d(b);
                    if (da != db)
                        return da < db;
                    return std::tie(std::get<0>(a), std::get<1>(a), std::get<3>(a), std::get<2>(a)) <
                           std::tie(std::get<0>(b), std::get<1>(b), std::get<3>(b), std::get<2>(b));
                }
            };
            int cx = 0, cz = 0;
            std::set<Key, Less> set;
        };
        NearestQueue reqQueue;
        NearestQueue reqQueueFar;
        struct ColumnInfo {
            int dim = 0, firstSubY = 0, slots = 0;
            std::vector<uint8_t> biomes;
        };
        std::unordered_map<ChunkPos, ColumnInfo, ChunkPosHash> columns;
        int nearRadius = 1 << 20;
        int lodScanCentre[2] = {INT32_MIN, INT32_MIN};
        int lodScanRadius = -1;
        std::map<std::tuple<int, int, int, int>, std::chrono::steady_clock::time_point> inflight;
        std::map<std::tuple<int, int, int, int>, int> retries;
        static constexpr int kMaxSubChunkRetries = 3;
        std::map<std::pair<int, int>, int> colPending;

        struct BlobWait {
            std::vector<uint64_t> hashes;
            std::vector<std::vector<uint8_t>> parts;
            std::vector<bool> filled;
            size_t missing = 0;
            std::optional<proto::LevelChunkPacket> column;
            std::tuple<int, int, int, int> slot{};
            ChunkLoadContext context;
            std::vector<uint8_t> tail;
            std::chrono::steady_clock::time_point askedAt;
            int asks = 0;
        };
        std::mutex blobMutex;
        uint64_t nextBlobWait = 0;
        std::unordered_map<uint64_t, BlobWait> blobWaits;
        std::unordered_map<uint64_t, std::vector<uint64_t>> blobWaiters;
        std::atomic<uint64_t> statBlobHit{0}, statBlobMiss{0};
        struct SubChunkBody {
            std::tuple<int, int, int, int> key{};
            ChunkLoadContext context;
            std::vector<uint8_t> owned;
            const std::vector<uint8_t>* borrowed = nullptr;
            bool allAir = false;
            bool hasData = true;
            bool retry = false;
            bool requireLatest = false;
            const std::vector<uint8_t>& Bytes() const {
                return borrowed ? *borrowed : owned;
            }
        };
    };
}
