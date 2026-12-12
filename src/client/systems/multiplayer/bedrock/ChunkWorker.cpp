#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "util/SimClock.hpp"
#include "util/GamePerformance.hpp"
#include "util/SystemInfo.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/systems/multiplayer/DeviceProfile.hpp"
#include "client/systems/multiplayer/DefaultSkinGeometry.hpp"

#include "network/bedrock/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/bedrock/LoginClaims.hpp"
#include "network/bedrock/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/bedrock/BatchCodec.hpp"

#include <algorithm>
#include <utility>
#include <unordered_set>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <streambuf>
#include <thread>
#include "util/Log.hpp"

namespace perlin {
    using namespace batchcodec;
    using proto::LevelChunkPacket;
    using proto::SubChunkEntryEntry;
    using proto::SubChunkEntryEntryResult;
    using proto::SubchunkPacket;
    using proto::Blob;
    using proto::ClientCacheBlobStatusPacket;
    using proto::ClientCacheMissResponsePacket;
    using proto::SubchunkRequestPacket;

    namespace {
        thread_local const Level* chunkDispatchLevel = nullptr;
        thread_local uint64_t chunkDispatchGeneration = 0;

        class ChunkDispatchScope {
        public:
            ChunkDispatchScope(const Level& level, uint64_t generation)
                : previousLevel(chunkDispatchLevel), previousGeneration(chunkDispatchGeneration) {
                chunkDispatchLevel = &level;
                chunkDispatchGeneration = generation;
            }
            ~ChunkDispatchScope() {
                chunkDispatchLevel = previousLevel;
                chunkDispatchGeneration = previousGeneration;
            }

        private:
            const Level* previousLevel;
            uint64_t previousGeneration;
        };

    }
    uint64_t GameSession::ReceivedChunkGeneration(const Level& level) {
        return chunkDispatchLevel == &level ? chunkDispatchGeneration : level.IngestGeneration();
    }
    void GameSession::StartChunkWorker() {
        if (chunkPipeline.thread.joinable())
            return;
        {
            std::lock_guard lock(chunkPipeline.mutex);
            chunkPipeline.stop = false;
        }
        if (!chunkPipeline.decodePool)
            chunkPipeline.decodePool = std::make_unique<ThreadPool>(
                WorkerOverride(std::getenv("PERLIN_DECODE_THREADS"), DefaultRenderWorkers().decode, 0, 32),
                true, "perlin-decode");
        chunkPipeline.thread = std::thread([this] {
            NameThisThread("perlin-chunknet");
            ChunkWorkerMain();
        });
    }

    void GameSession::StopChunkWorker() {
        {
            std::lock_guard<std::mutex> lk(chunkPipeline.mutex);
            chunkPipeline.stop = true;
            ++chunkPipeline.cancellation;
            chunkPipeline.completed = chunkPipeline.submitted;
            chunkPipeline.in.clear();
            chunkPipeline.queuedBytes = 0;
        }
        chunkPipeline.cv.notify_all();
        chunkPipeline.completionCv.notify_all();
        if (chunkPipeline.thread.joinable())
            chunkPipeline.thread.join();
        // A subsequent start must get live workers, not a stopped pool.
        if (chunkPipeline.decodePool)
            chunkPipeline.decodePool->Stop();
        chunkPipeline.decodePool.reset();
    }

    void GameSession::QueueChunkPacket(uint32_t id, const std::vector<uint8_t>& body,
                                       const net::context::Settings& codec) {
        {
            std::lock_guard lock(chunkPipeline.mutex);
            if (chunkPipeline.stop)
                return;
            chunkPipeline.in.push_back({id, body, codec, ReceivedChunkGeneration(netLevel),
                                        ++chunkPipeline.submitted, chunkPipeline.cancellation});
            chunkPipeline.queuedBytes += body.size();
        }
        chunkPipeline.cv.notify_one();
    }

    bool GameSession::ChunkReceiveBackpressured() {
        std::lock_guard lock(chunkPipeline.mutex);
#ifdef PERLIN_MOBILE
        constexpr size_t maxBytes = (sizeof(void*) == 4 ? 4u : 8u) << 20;
#else
        constexpr size_t maxBytes = 16u << 20;
#endif
        return chunkPipeline.queuedBytes + chunkPipeline.activeBytes >= maxBytes ||
               chunkPipeline.in.size() + chunkPipeline.activeCount >= 512;
    }

    void GameSession::CancelQueuedChunkWork() {
        {
            std::lock_guard lock(chunkPipeline.mutex);
            chunkPipeline.in.clear();
            chunkPipeline.queuedBytes = 0;
            ++chunkPipeline.cancellation;
            chunkPipeline.completed = chunkPipeline.submitted;
        }
        chunkPipeline.completionCv.notify_all();
    }

    GameSession::ChunkBarrierResult GameSession::WaitForEarlierChunkWork(uint64_t generation) {
        std::unique_lock lock(chunkPipeline.mutex);
        if (chunkPipeline.stop)
            return ChunkBarrierResult::Cancelled;
        // A sent-packet observer cannot synchronously read the unfinished world
        // dispatch that is calling it, or reorder an entire UI lifecycle safely.
        if (chunkPipeline.workerId == std::this_thread::get_id())
            return ChunkBarrierResult::Reentrant;
        const uint64_t watermark = chunkPipeline.submitted;
        const uint64_t cancellation = chunkPipeline.cancellation;
        ++chunkPipeline.barrierWaiters;
        chunkPipeline.completionCv.notify_all();
        chunkPipeline.completionCv.wait(lock, [&] {
            return chunkPipeline.completed >= watermark || chunkPipeline.cancellation != cancellation ||
                   chunkPipeline.stop;
        });
        --chunkPipeline.barrierWaiters;
        if (chunkPipeline.cancellation != cancellation || chunkPipeline.stop ||
            generation != netLevel.IngestGeneration())
            return ChunkBarrierResult::Cancelled;
        return ChunkBarrierResult::Ready;
    }

    void GameSession::ChunkWorkerMain() {
        std::deque<ChunkPacket> batch;
        {
            std::lock_guard lock(chunkPipeline.mutex);
            chunkPipeline.workerId = std::this_thread::get_id();
        }
        for (;;) {
            {
                std::unique_lock lock(chunkPipeline.mutex);
                chunkPipeline.busy = false;
                chunkPipeline.completionCv.notify_all();
                chunkPipeline.cv.wait(lock, [&] {
                    return chunkPipeline.stop || !chunkPipeline.in.empty();
                });
                if (chunkPipeline.stop) {
                    chunkPipeline.workerId = {};
                    chunkPipeline.completionCv.notify_all();
                    return;
                }
                batch.swap(chunkPipeline.in);
                chunkPipeline.activeBytes = std::exchange(chunkPipeline.queuedBytes, 0);
                chunkPipeline.activeCount = batch.size();
                chunkPipeline.busy = true;
            }
            for (auto& packet : batch) {
                bool current;
                {
                    std::lock_guard lock(chunkPipeline.mutex);
                    current = !chunkPipeline.stop && packet.cancellation == chunkPipeline.cancellation;
                }
                if (current && !Cancelled() && packet.generation == netLevel.IngestGeneration()) {
                    const ChunkDispatchScope chunkScope(netLevel, packet.generation);
                    const net::context::ScopedSettings codecScope(packet.codec);
                    dispatcher.Dispatch(packet.id, packet.body.data(), packet.body.size());
                }
                {
                    std::lock_guard lock(chunkPipeline.mutex);
                    chunkPipeline.activeBytes -= packet.body.size();
                    std::vector<uint8_t>().swap(packet.body);
                    --chunkPipeline.activeCount;
                    chunkPipeline.completed = std::max(chunkPipeline.completed, packet.sequence);
                }
                chunkPipeline.completionCv.notify_all();
            }
            batch.clear();
        }
    }

    void GameSession::PruneChunks(int centerX, int centerZ, int radius) {
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        auto outside = [&](const ChunkPos& p) {
            return ChunkBounds::Outside(p.x, p.z, centerX, centerZ, radius);
        };
        std::vector<ChunkPos> loaded;
        netLevel.CollectOutsideChunks(centerX, centerZ, radius, loaded);
        for (const ChunkPos& p : loaded) {
            netLevel.RemoveChunk(p.x, p.z);
            blockEntities.RemoveChunk(p.x, p.z);
            NoteModChunk(false, p.x, p.z);
        }
        std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
        // A publisher radius reduction can remove tens of thousands of
        // columns. Sweep each request container once, not once per column.
        std::erase_if(chunkPipeline.columns, [&](const auto& entry) {
            return outside(entry.first);
        });
        loadProgress.seenColumns.EraseOutside(centerX, centerZ, radius);
        chunkPipeline.loadOrder.ForgetOutside(centerX, centerZ, radius);
        ForgetColumnRequestsIf(outside, false);
    }

    // Caller holds both chunkCommitMutex and reqMutex. Keep load tickets and
    // actual queued requests in sync; erased requestedSlots alone did not stop
    // the nearest queues from sending stale subchunk requests.
    void GameSession::ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                             bool forgetLoadOrder) {
        if (forgetLoadOrder)
            chunkPipeline.loadOrder.ForgetColumnsIf(discard);
        std::erase_if(chunkPipeline.changes, [&](const auto& entry) {
            return discard(entry.first);
        });
        const auto inColumn = [&](const std::tuple<int, int, int, int>& key) {
            return discard({std::get<1>(key), std::get<3>(key)});
        };
        std::erase_if(chunkPipeline.inflight, [&](const auto& entry) {
            return inColumn(entry.first);
        });
        std::erase_if(chunkPipeline.retries, [&](const auto& entry) {
            return inColumn(entry.first);
        });
        std::erase_if(chunkPipeline.requestedSlots, inColumn);
        chunkPipeline.reqQueue.EraseIf(inColumn);
        chunkPipeline.reqQueueFar.EraseIf(inColumn);
        std::erase_if(chunkPipeline.colPending, [&](const auto& entry) {
            return discard({entry.first.first, entry.first.second});
        });
    }

    void GameSession::OnGamePacket(uint32_t id, const std::vector<uint8_t>& body, bool injected) {
        if (Cancelled())
            return;
        const net::context::Settings codec = PacketCodecSettings();
        const net::context::ScopedSettings codecScope(codec);
        networkStats.diagPackets++;
        networkStats.rxBytes += body.size();
        networkStats.diagLastId = id;
        networkStats.lastPacketMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count();
        {
            std::lock_guard<std::mutex> lk(networkStats.idCountMutex);
            networkStats.idCounts[id]++;
        }
        if (observers.onPacket)
            observers.onPacket(id, body);
        if (observers.tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(observers.tapMutex);
            if (observers.recordTap)
                observers.recordTap(injected ? 2 : 0, id, body);
        }
        if (observers.dropActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(observers.dropMutex);
            if (std::ranges::find(observers.dropped, id) != observers.dropped.end())
                return;
        }
        {
            static std::atomic<unsigned> dumped{0};
            const unsigned number = dumped.load(std::memory_order_relaxed);
            if (number < 12 && dumped.fetch_add(1, std::memory_order_relaxed) < 12) {
                static const char* hx = "0123456789abcdef";
                std::string h;
                for (size_t i = 0; i < body.size() && i < 64; i++) {
                    h += hx[body[i] >> 4];
                    h += hx[body[i] & 15];
                }
                Log("net", "packet #{} id {} len {} hex {}", number + 1, id, body.size(), h);
            }
        }
        {
            static std::set<uint32_t> seen;
            static std::mutex seenMutex;
            std::lock_guard lock(seenMutex);
            if (seen.insert(id).second)
                Log("net", "first {} (id {}, {} bytes)", PacketName(id), id, body.size());
        }

        packetlog::Record(false, id, body.data(), body.size());
        if (id == LevelChunkPacket::kId || id == SubchunkPacket::kId ||
            id == ClientCacheMissResponsePacket::kId || id == proto::UpdateBlockPacket::kId ||
            id == proto::UpdateBlockSyncedPacket::kId || id == proto::UpdateSubchunkBlocksPacket::kId ||
            id == proto::BlockEntityDataPacket::kId) {
            QueueChunkPacket(id, body, codec);
            return;
        }
        bool worldRead = id == proto::ContainerOpenPacket::kId || id == proto::OpenSignPacket::kId;
        if (id == proto::LevelEventPacket::kId) {
            proto::LevelEventPacket event;
            net::ReadStream stream(body.data(), body.size());
            if (proto::Read(stream, event))
                worldRead = event.event == proto::LevelEventPacketEvent::BlockStartBreak ||
                            event.event == proto::LevelEventPacketEvent::BlockBreakSpeed ||
                            event.event == proto::LevelEventPacketEvent::BlockStopBreak;
        }
        if (worldRead) {
            const uint64_t generation = ReceivedChunkGeneration(netLevel);
            const auto barrier = WaitForEarlierChunkWork(generation);
            if (barrier == ChunkBarrierResult::Cancelled)
                return;
            if (barrier == ChunkBarrierResult::Reentrant) {
                Log("chunk", "cancelled reentrant world-reading packet {} from the chunk worker",
                    PacketName(id));
                return;
            }
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            dispatcher.Dispatch(id, body.data(), body.size());
            return;
        }
        dispatcher.Dispatch(id, body.data(), body.size());
    }

}
