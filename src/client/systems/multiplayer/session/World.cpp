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
    void GameSession::DropFormsForWorldChange() {
        {
            std::lock_guard<std::mutex> lk(serverUi.mutex);
            serverUi.pendingForms.clear();
            serverUi.openBook.reset();
            javaPlay.forms.clear();
            serverUi.signForms.clear();
            serverUi.pendingDdui.clear();
            serverUi.openDdui.clear();
            serverUi.dduiState.Clear();
        }
        serverUi.formClosed = true;
    }

    void GameSession::ResetWorldForDimension() {
        ClearLocalActors();
        loadProgress.viewRadiusChunks = 0;
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        DropFormsForWorldChange();
        CancelQueuedChunkWork();
        netLevel.Clear();
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        chunkPipeline.changes.clear();
        blockEntities.Clear();
        {
            std::lock_guard<std::mutex> blk(chunkPipeline.blobMutex);
            chunkPipeline.blobWaits.clear();
            chunkPipeline.blobWaiters.clear();
        }
        std::lock_guard<std::mutex> lk(loadProgress.reqMutex);
        loadProgress.seenColumns.clear();
        chunkPipeline.requestedSlots.clear();
        chunkPipeline.colPending.clear();
        chunkPipeline.reqQueue = {};
        chunkPipeline.reqQueueFar = {};
        chunkPipeline.columns.clear();
        chunkPipeline.lodScanCentre[0] = chunkPipeline.lodScanCentre[1] = INT32_MIN;
        chunkPipeline.inflight.clear();
        chunkPipeline.retries.clear();
    }
}
