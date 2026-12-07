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

#include "network/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/LoginClaims.hpp"
#include "network/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/BatchCodec.hpp"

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

        uint64_t ReceivedChunkGeneration(const Level& level) {
            return chunkDispatchLevel == &level ? chunkDispatchGeneration : level.IngestGeneration();
        }


        struct CachedLogin {
            std::shared_ptr<EC_KEY> key;
            xbox::Credentials creds;
            int64_t expires = 0;
            std::shared_future<bool> pending;
        };
        std::mutex gLoginMutex;
        std::map<std::string, CachedLogin> gLogins;

        int64_t TokenExpiry(const std::string& jwt) {
            const size_t a = jwt.find('.');
            const size_t b = a == std::string::npos ? a : jwt.find('.', a + 1);
            if (b == std::string::npos)
                return 0;
            const auto payload = json::Document::Parse(B64UrlDecode(jwt.substr(a + 1, b - a - 1)));
            return payload ? static_cast<int64_t>(payload->root()["exp"].number(0)) : 0;
        }

        int64_t NowSeconds() {
            return std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }

        bool Fresh(const CachedLogin& c) {
            return c.key && c.expires - NowSeconds() > 300;
        }

        void StoreLogin(const std::string& loginKey, EC_KEY* key, const xbox::Credentials& creds) {
            if (loginKey.empty() || !key)
                return;
            EC_KEY_up_ref(key);
            std::lock_guard lock(gLoginMutex);
            CachedLogin& c = gLogins[loginKey];
            c.key = std::shared_ptr<EC_KEY>(key, EC_KEY_free);
            c.creds = creds;
            c.expires = TokenExpiry(creds.multiplayerToken);
        }
    }

    using namespace batchcodec;
    using proto::LevelChunkPacket;
    using proto::PlayerAuthInputPacket;
    using proto::SubChunkEntryEntry;
    using proto::SubChunkEntryEntryResult;
    using proto::SubchunkPacket;
    using proto::Blob;
    using proto::ClientCacheBlobStatusPacket;
    using proto::ClientCacheMissResponsePacket;
    using proto::SubchunkRequestPacket;

    namespace {
        bool IsRequestMode(const LevelChunkPacket& p) {
            return p.highestSubchunkCount.has_value();
        }
        int RequestSlots(const LevelChunkPacket& p, int dimensionSlots) {
            if (!p.highestSubchunkCount)
                return 0;
            const int32_t limit = *p.highestSubchunkCount;
            if (limit < 0)
                return dimensionSlots;
            return std::min(limit + 1, dimensionSlots);
        }
    }

    GameSession::GameSession() {
        RegisterPacketHandlers();
        StartChunkWorker();
    }
    GameSession::~GameSession() {
        Disconnect();
        StopChunkWorker();
    }

    void GameSession::StartChunkWorker() {
        {
            std::lock_guard lock(chunkMutex);
            chunkStop = false;
        }
        if (!decodePool)
            decodePool = std::make_unique<ThreadPool>(WorkerOverride(std::getenv("PERLIN_DECODE_THREADS"), DefaultRenderWorkers().decode, 0, 32), true, "perlin-decode");
        chunkThread = std::thread([this] {
            NameThisThread("perlin-chunknet");
            ChunkWorkerMain();
        });
    }

    void GameSession::StopChunkWorker() {
        {
            std::lock_guard<std::mutex> lk(chunkMutex);
            chunkStop = true;
            ++chunkCancellation;
            chunkCompleted = chunkSubmitted;
            chunkIn.clear();
        }
        chunkCv.notify_all();
        chunkCompletionCv.notify_all();
        if (chunkThread.joinable())
            chunkThread.join();
        if (decodePool)
            decodePool->Stop();
    }

    void GameSession::QueueChunkPacket(uint32_t id, const std::vector<uint8_t>& body,
                                           const net::context::Settings& codec) {
        {
            std::lock_guard lock(chunkMutex);
            chunkIn.push_back({id, body, codec, ReceivedChunkGeneration(netLevel), ++chunkSubmitted});
        }
        chunkCv.notify_one();
    }

    void GameSession::CancelQueuedChunkWork() {
        {
            std::lock_guard lock(chunkMutex);
            chunkIn.clear();
            ++chunkCancellation;
            chunkCompleted = chunkSubmitted;
        }
        chunkCompletionCv.notify_all();
    }

    GameSession::ChunkBarrierResult GameSession::WaitForEarlierChunkWork(uint64_t generation) {
        std::unique_lock lock(chunkMutex);
        if (chunkStop)
            return ChunkBarrierResult::Cancelled;
        // A sent-packet observer cannot synchronously read the unfinished world
        // dispatch that is calling it, or reorder an entire UI lifecycle safely.
        if (chunkWorkerId == std::this_thread::get_id())
            return ChunkBarrierResult::Reentrant;
        const uint64_t watermark = chunkSubmitted;
        const uint64_t cancellation = chunkCancellation;
        ++chunkBarrierWaiters;
        chunkCompletionCv.notify_all();
        chunkCompletionCv.wait(lock, [&] {
            return chunkCompleted >= watermark || chunkCancellation != cancellation || chunkStop;
        });
        --chunkBarrierWaiters;
        if (chunkCancellation != cancellation || chunkStop || generation != netLevel.IngestGeneration())
            return ChunkBarrierResult::Cancelled;
        return ChunkBarrierResult::Ready;
    }

    void GameSession::ChunkWorkerMain() {
        std::deque<ChunkPacket> batch;
        {
            std::lock_guard lock(chunkMutex);
            chunkWorkerId = std::this_thread::get_id();
        }
        for (;;) {
            {
                std::unique_lock lock(chunkMutex);
                chunkBusy = false;
                chunkCv.wait(lock, [&] { return chunkStop || !chunkIn.empty(); });
                if (chunkStop) {
                    chunkWorkerId = {};
                    return;
                }
                batch.swap(chunkIn);
                chunkBusy = true;
            }
            for (auto& packet : batch) {
                if (!Cancelled() && packet.generation == netLevel.IngestGeneration()) {
                    const ChunkDispatchScope chunkScope(netLevel, packet.generation);
                    const net::context::ScopedSettings codecScope(packet.codec);
                    dispatcher.Dispatch(packet.id, packet.body.data(), packet.body.size());
                }
                {
                    std::lock_guard lock(chunkMutex);
                    chunkCompleted = std::max(chunkCompleted, packet.sequence);
                }
                chunkCompletionCv.notify_all();
            }
            batch.clear();
        }
    }

    const char* GameSession::PacketName(uint32_t id) {
        return proto::PacketName(id);
    }

    namespace {

        std::optional<proto::LoginPacket>
        BuildOfflineLogin(int protocol, const std::string& playerName, const std::string& gameVersion,
                          const std::string& serverAddress, ClientIdentity& identity, int maxViewDistance,
                          const LoadedSkin& loadedSkin, const xbox::Credentials* online,
                          const std::string& nonce, std::string& error) {
            if (!identity.Valid() || identity.MultiplayerToken().empty()) {
                error = "no client identity";
                return std::nullopt;
            }
            std::string cpk = identity.PublicKeyB64();
            if (cpk.empty()) {
                error = "no identity public key";
                return std::nullopt;
            }

            auto signJwt = [&](const auto& header, const auto& payload) -> std::string {
                std::string h = B64Url(json::Write(header));
                std::string p = B64Url(json::Write(payload));
                std::vector<uint8_t> raw;
                if (!identity.Sign(h + "." + p, raw))
                    return {};
                return h + "." + p + "." + B64Url(raw.data(), raw.size());
            };

            const std::string identityJson =
                BuildIdentityJson(identity, online ? &online->chainJson : nullptr, error, playerName);
            if (identityJson.empty())
                return std::nullopt;

            const std::string skinData =
                loadedSkin.hasSkin() ? std::string(loadedSkin.skinRgba.begin(), loadedSkin.skinRgba.end())
                                     : std::string(64 * 64 * 4, '\xFF');
            std::random_device rd;
            const DeviceProfile device = LoadDeviceProfile();
            const int64_t clientRandomId =
                static_cast<int64_t>(((static_cast<uint64_t>(rd()) << 32) | rd()) >> 1);
            claims::ClientData skin;
            skin.ClientRandomId = clientRandomId;
            skin.MaxViewDistance = maxViewDistance;
            skin.DeviceId = device.id;
            skin.GameVersion = gameVersion;
            skin.SelfSignedId = DeriveSelfSignedId(clientRandomId, device.id);
            skin.SkinId = brand::MarkSkinId(std::string("default_") + (loadedSkin.slimArms ? "CustomSlim" : "Custom"));
            skin.SkinColor = "#b37b62";
            skin.ServerAddress = serverAddress;
            skin.Nonce = nonce;
            skin.SkinData = B64Standard(skinData);
            skin.ThirdPartyName = playerName;
            if (loadedSkin.hasSkin()) {
                skin.SkinImageWidth = loadedSkin.skinWidth;
                skin.SkinImageHeight = loadedSkin.skinHeight;
                skin.SkinId = brand::MarkSkinId(loadedSkin.skinId);
            }
            const char* geometry =
                loadedSkin.slimArms ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom";
            skin.ArmSize = loadedSkin.slimArms ? "slim" : "wide";
            skin.SkinGeometryData = kDefaultSkinGeometryB64;
            skin.SkinGeometryDataEngineVersion = B64Standard("0.0.0");
            skin.SkinResourcePatch =
                B64Standard(std::string("{\"geometry\":{\"default\":\"") + geometry + "\"}}");
            if (loadedSkin.hasCape()) {
                skin.CapeData =
                    B64Standard(std::string(loadedSkin.capeRgba.begin(), loadedSkin.capeRgba.end()));
                skin.CapeImageWidth = loadedSkin.capeWidth;
                skin.CapeImageHeight = loadedSkin.capeHeight;
                skin.CapeId = loadedSkin.capeId;
                skin.CapeOnClassicSkin = true;
            }
            skin.DeviceOS = 1;
            skin.DeviceModel = device.model;
            skin.PlatformType = 1;
            skin.CurrentInputMode = 1;
            skin.DefaultInputMode = 2;
            {
                const uint64_t gib = sysinfo::TotalMemory() >> 20;
                skin.MemoryTier = gib < 1536 ? 0 : gib < 2048 ? 1 : gib < 4096 ? 2 : gib < 8192 ? 3 : 4;
            }
            const claims::Header skinHeader{.x5u = cpk};
            std::string skinJwt = signJwt(skinHeader, skin);
            if (skinJwt.empty()) {
                error = "skin JWT failed";
                return std::nullopt;
            }

            if (online) {
                auto part = [](const std::string& jwt, size_t index) {
                    size_t from = 0;
                    for (size_t i = 0; i < index; i++) {
                        from = jwt.find('.', from);
                        if (from == std::string::npos)
                            return std::string();
                        from++;
                    }
                    const size_t to = jwt.find('.', from);
                    return to == std::string::npos ? std::string()
                                                   : B64UrlDecode(jwt.substr(from, to - from));
                };
                std::string tokenInfo = "unreadable", chainInfo = "unreadable";
                if (auto t = json::Document::Parse(part(identity.MultiplayerToken(), 1))) {
                    const json::View r = t->root();
                    tokenInfo = "iss=" + r["iss"].str() + " aud=" + r["aud"].str() +
                                " xid=" + r["xid"].str() + " xname=" + r["xname"].str() +
                                " mid=" + r["mid"].str() + " ipt=" + r["ipt"].str() + " cpk " +
                                (r["cpk"].str() == cpk ? "matches" : "DIFFERS FROM") + " our key";
                }
                if (auto c = json::Document::Parse(online->chainJson)) {
                    chainInfo.clear();
                    int links = 0;
                    for (const json::View link : c->root()["chain"].items()) {
                        links++;
                        if (auto p = json::Document::Parse(part(link.str(), 1))) {
                            const json::View extra = p->root()["extraData"];
                            if (extra["XUID"].isString())
                                chainInfo += "xuid=" + extra["XUID"].str() +
                                             " name=" + extra["displayName"].str() +
                                             " titleId=" + extra["titleId"].str() + " ";
                        }
                    }
                    chainInfo += "(" + std::to_string(links) + " links)";
                }
                Log("login", "multiplayer token: {}", tokenInfo);
                Log("login", "certificate chain: {}", chainInfo);
                Log("login",
                    "client data: DeviceOS={} model='{}' deviceId={} playFabId={} selfSignedId={} "
                    "thirdPartyName={} serverAddress={} gameVersion={} inputMode={}/{} platformType={}",
                    skin.DeviceOS, skin.DeviceModel, skin.DeviceId, skin.PlayFabId, skin.SelfSignedId,
                    skin.ThirdPartyName, skin.ServerAddress, skin.GameVersion, skin.CurrentInputMode,
                    skin.DefaultInputMode, skin.PlatformType);
            }
            proto::LoginPacket login;
            login.protocolVersion = protocol;
            login.tokens.identity = identityJson;
            login.tokens.client = skinJwt;
            return login;
        }

    }

    bool GameSession::Connect(const std::string& host, uint16_t port) {
        if (javaMode) return ConnectJava(host, port);
        const bool direct = !friendLease && !injectedTransport;
        bool connected = ConnectImpl(host, port, false);
        if (!connected && direct && session::ShouldRetryLoginProtocol(serverProtocol.load(), protocolOverride,
                                                        !Cancelled() && loginRejectedAsOutdated)) {
            Log("bedrock", "initial login rejected protocol {} as outdated; retrying once with {}",
                serverProtocol.load(), kBedrockProtocol);
            ResetForTransfer();
            connected = ConnectImpl(host, port, false, true);
        }
        return connected;
    }

    void GameSession::SetDisconnectInfo(int reason, const std::string& message, bool lost) {
        std::lock_guard<std::mutex> lk(disconnectMutex);
        if (disconnectInfo.happened && !lost)
            return;
        disconnectInfo.happened = true;
        disconnectInfo.reason = reason;
        disconnectInfo.message = message;
        disconnectInfo.connectionLost = lost;
    }

    void GameSession::SetOutdated(int who) {
        const int theirs = net ? net->Info().advertisedProtocol : 0;
        const std::string version = net ? net->Info().advertisedVersion : std::string();
        const int attempted = serverProtocol.load(std::memory_order_relaxed);
        const bool informative = session::IsInformativeAdvertisement(theirs, version);

        if (who == 0 && informative && theirs != attempted)
            who = theirs > attempted ? 1 : 2;
        if (who == 0)
            return;
        std::lock_guard<std::mutex> lk(disconnectMutex);
        disconnectInfo.happened = true;
        disconnectInfo.outdated = who;
        disconnectInfo.serverProtocol = informative ? theirs : 0;
        disconnectInfo.serverVersion = informative ? version : std::string();
        disconnectInfo.clientProtocol = attempted;
        disconnectInfo.clientVersion = gameVersion;
    }

    bool GameSession::RequestReconnect() {
        if (javaMode || lastHost.empty() || transferring || (net && net->IsLocalLoopback()))
            return false;
        transferHost = lastHost;
        transferPort = lastPort;
        {
            std::lock_guard<std::mutex> lk(disconnectMutex);
            disconnectInfo = DisconnectInfo{};
        }
        transferRequested = true;
        return true;
    }

    bool GameSession::FinishAuthentication() {
        if (!authTask.valid())
            return true;
        const auto result = authTask.get();
        if (!result.first) {
            lastError = "online login failed: " + result.second;
            state = State::Failed;
            return false;
        }
        if (swapKey) {
            identity = std::make_unique<ClientIdentity>(swapKey.get());
            swapKey.reset();
        }
        identity->SetMultiplayerToken(onlineCreds.multiplayerToken, onlineCreds.issuer);
        if (!onlineCreds.gamertag.empty())
            playerName = onlineCreds.gamertag;
        return true;
    }

    bool GameSession::ConnectImpl(const std::string& host, uint16_t port, bool transfer, bool retryCurrent) {
        if (Cancelled()) return false;
        const bool embedded = injectedTransport && injectedTransport->IsLocalLoopback();
        const bool direct = !injectedTransport && !friendLease;
        loginRejectedAsOutdated = false;
        const int previousProtocol = serverProtocol.load(std::memory_order_relaxed);
        const std::string previousVersion = gameVersion;
        lastHost = host;
        lastPort = port;
        {
            std::lock_guard<std::mutex> lk(disconnectMutex);
            disconnectInfo = DisconnectInfo{};
        }
        if (!transfer)
            Disconnect();
        shieldItemId = -1;
        // Item registries merge within a connection; start each one empty.
        ServerBlocks::Instance().ClearItems();
        ResetServerGui();
        cameraEffects.Reset();
        ResetPlayerAbilities();
        ResetPlayerAttributes();
        chargedItemUseReset = false;
        serverUsingItem = false;
        serverStoppedUsingItem = false;
        ChunkCodec::ResetDimensions();
        lastError.clear();
        state = State::Connecting;
        diagLostLogged = false;
        ResetMovementProtocolState();
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
        latencyRequests = 0;
        latencyReplies = 0;
        latencyReplyFailures = 0;
        batchPipelineAttempted = false;
        receiveLatency = {};
        codecLatency = {};
        dispatchLatency = {};
        { std::lock_guard lock(txMutex); transmitLatency = {}; }
        transportPingMs = -1.0f;
        nextTransportSample = {};

        {
            std::lock_guard lk(statusMutex);
            ++itemStateRevision;
            itemSlotRevisions.fill(0);
            itemCooldownRevisions.clear();
            ResetContainerStateLocked();
            ForgetInventoryRequestsLocked(false);
            activeEffects.clear();
            pendingMovementEffects.clear();
            pendingEffectUpdates.clear();
            serverMotions.clear();
            itemCooldowns.Clear();
            itemCooldownDefinitions.clear();
            itemNames.clear();
            recipeUnlocks.Clear();
            creative.groups.clear();
            creative.items.clear();
            ++creative.version;
            creativeRaw.clear();
        }

        {
            std::lock_guard<std::mutex> lk(txMutex);
            cipher.reset();
            net.reset();
        }
        packs.Reset();
        packsExpected = 0;
        if (transfer && identity && identity->Valid()) {
        } else {

            std::shared_ptr<EC_KEY> cachedKey;
            int64_t cachedMinutes = 0;

            std::shared_future<bool> pendingLogin;
            onlineCreds = {};
            if ((account || embedded) && !accountKey.empty()) {
                std::lock_guard lock(gLoginMutex);
                if (const auto it = gLogins.find(accountKey); it != gLogins.end()) {
                    const CachedLogin& c = it->second;
                    if (!embedded && c.pending.valid() &&
                        c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                        pendingLogin = c.pending;
                    else if (Fresh(c)) {
                        cachedKey = c.key;
                        onlineCreds = c.creds;
                        cachedMinutes = (c.expires - NowSeconds()) / 60;
                    }
                }
            }
            identity = cachedKey ? std::make_unique<ClientIdentity>(cachedKey.get())
                                 : std::make_unique<ClientIdentity>();
            if (!identity->Valid()) {
                lastError = "identity keygen failed";
                state = State::Failed;
                return false;
            }
            playerUuid = RandomUuid();
            if (cachedKey) {
                Log("auth", "reusing the sign-in from earlier ({} min left)", cachedMinutes);
                authTask =
                    std::async(std::launch::deferred, [] { return std::make_pair(true, std::string()); });
            } else if (pendingLogin.valid()) {
                const std::string publicKey = identity->PublicKeyB64();
                ClientIdentity* identityPtr = identity.get();
                authTask = std::async(std::launch::async, [this, pendingLogin, publicKey, identityPtr] {
                    pendingLogin.wait();
                    {
                        std::lock_guard lock(gLoginMutex);
                        if (const CachedLogin& c = gLogins[accountKey]; Fresh(c)) {
                            onlineCreds = c.creds;
                            swapKey = c.key;
                            return std::make_pair(true, std::string());
                        }
                    }
                    std::string authError;
                    const bool ok = account->LoginMinecraft(publicKey, "1.26.60", onlineCreds, authError);
                    if (ok)
                        StoreLogin(accountKey, identityPtr->Key(), onlineCreds);
                    return std::make_pair(ok, authError);
                });
            } else if (account && !embedded) {
                constexpr const char* kServiceGameVersion = "1.26.60";
                ClientIdentity* identityPtr = identity.get();
                const std::string publicKey = identity->PublicKeyB64();
                authTask =
                    std::async(std::launch::async, [this, publicKey, kServiceGameVersion, identityPtr] {
                        std::string authError;
                        const bool ok =
                            account->LoginMinecraft(publicKey, kServiceGameVersion, onlineCreds, authError);
                        if (ok)
                            StoreLogin(accountKey, identityPtr->Key(), onlineCreds);
                        return std::make_pair(ok, authError);
                    });
            } else if (identity->BuildMultiplayerToken(playerName, playerUuid).empty()) {
                lastError = "multiplayer token build failed";
                state = State::Failed;
                return false;
            }
        }
        Log("perlin", "connecting to {}:{} transport=nethernet", host, port);
        if (!FinishAuthentication() || Cancelled()) return false;
        if (injectedTransport) {
            net = std::move(injectedTransport);
        } else {
            SignalingRoute route = signalingRoute;
            if (transfer || route.port == 0) {
                route.port = port;
                if (transfer) route.https = host != "localhost" && host != "127.0.0.1" && host != "::1";
                route.fallbackPort = route.https && port == 19132 ? 443 : 0;
                route.httpFallback = route.https;
            }
            auto nether = std::make_unique<NetherNet>();
            const nethernet::JoinPreference preference{previousProtocol, previousVersion, protocolOverride,
                                                       versionOverride, transfer, retryCurrent};
            if (!(friendLease ? nether->ConnectFriend(*friendLease, *identity)
                              : nether->Connect(host, route, *identity, 10, preference))) {
                lastError = "transport: NetherNet: " + nether->LastError();
                state = State::Failed;
                return false;
            }
            net = std::move(nether);
        }
        if (Cancelled()) { net->Disconnect(); return false; }
        Log("perlin", "connected via NetherNet");
        serverProtocol = net->Info().protocol;
        if (serverProtocol <= 0) {
            lastError = net->LastError().empty() ? "server reported no protocol version" : net->LastError();
            state = State::Failed;
            return false;
        }

        serverAddress = friendLease ? friendLease->hostNetworkId : host + ":" + std::to_string(port);
        gameVersion = net->Info().version;
        if (gameVersion.empty())
            gameVersion = "1.26.60";
        if (!direct) {
            const auto protocolSelection = session::SelectLoginProtocol(
                serverProtocol.load(std::memory_order_relaxed), net->Info().advertisedProtocol,
                previousProtocol, transfer, protocolOverride, retryCurrent);
            using ProtocolSource = session::LoginProtocolSelection::Source;
            if (protocolSelection.source == ProtocolSource::Override) {
                Log("bedrock", "announcing protocol {} ({}) instead of {}", protocolOverride,
                    versionOverride.empty() ? gameVersion : versionOverride, serverProtocol.load());
                serverProtocol = protocolOverride;
                if (!versionOverride.empty())
                    gameVersion = versionOverride;
            } else if (protocolSelection.source == ProtocolSource::CurrentRetry) {
                serverProtocol = protocolSelection.protocol;
                gameVersion = kBedrockVersion;
                Log("bedrock", "retrying the destination with current protocol {} ({})",
                    serverProtocol.load(), gameVersion);
            } else if (protocolSelection.source == ProtocolSource::Advertisement) {
                const int theirs = protocolSelection.protocol;
                Log("bedrock", "speaking the server's protocol {} ({})", theirs, net->Info().advertisedVersion);
                serverProtocol = theirs;
                if (!net->Info().advertisedVersion.empty())
                    gameVersion = net->Info().advertisedVersion;
            } else if (protocolSelection.source == ProtocolSource::Transfer) {
                serverProtocol = protocolSelection.protocol;
                if (!previousVersion.empty())
                    gameVersion = previousVersion;
                Log("bedrock", "keeping protocol {} ({}) across transfer; destination advertises {}",
                    serverProtocol.load(), gameVersion, net->Info().advertisedProtocol);
            }
        }
        net::context::SetProtocol(serverProtocol);
        Log("bedrock", "login profile: protocol {} version {}", serverProtocol.load(), gameVersion);
        if (!SendRequestNetworkSettings()) {
            lastError = "failed to send RequestNetworkSettings";
            state = State::Failed;
            return false;
        }
        state = State::WaitingNetworkSettings;
        if (!FinishAuthentication())
            return false;

        auto start = std::chrono::steady_clock::now();
        uint64_t seenPackets = diagPackets;
        while (!Cancelled() && state != State::InGame && state != State::Failed) {
            Update();
            if (diagPackets != seenPackets) {
                seenPackets = diagPackets;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(60)) {
                lastError = "handshake timed out in state " + std::to_string(static_cast<int>(state.load()));
                state = State::Failed;
            }
            if (state == State::InGame || state == State::Failed) break;
            if (net && net->SupportsReceiveWait())
                net->WaitForData(std::chrono::milliseconds(10));
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return !Cancelled() && state == State::InGame;
    }

    void GameSession::Retire() {
        CancelConnect();
        Disconnect();
        StopChunkWorker();
    }

    void GameSession::Disconnect() {
        transferRequested = false;
        if (transferThread.joinable() && std::this_thread::get_id() != transferThreadId)
            transferThread.join();
        state = State::Disconnected;
        if (javaConnection) javaConnection->Close();
        StopBatchPipeline();
        if (net)
            net->Disconnect();
        { std::lock_guard<std::mutex> lk(scriptMutex); scriptMessages.Clear(); }
        entities.ClearServerAnimations();
        compressEnabled = false;
        cacheStatusSent = false;
        packsCompletedSent = false;
        radiusSent = false;
        localRadiusLimited = false;
    }

    bool GameSession::Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable) {
        if (javaMode || packetId > wire::PacketHeader::kIdMask)
            return false;
        // Every caller binds the settings for these bytes. Keep that snapshot
        // through taps and logging even if a reconnect changes the session.
        if (sentTapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(tapMutex);
            if (sentTap)
                sentTap(packetId, body);
        }
        if (replayMode)
            return true;
        packetlog::Record(true, packetId, body.data(), body.size());
        if ((packetId == 144 || packetId == 36 || packetId == 44 || packetId == 31) &&
            tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(tapMutex);
            if (recordTap)
                recordTap(1, packetId, body);
        }
        if (dropOutActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(dropMutex);
            if (std::ranges::find(droppedOut, packetId) != droppedOut.end())
                return true;
        }
        const auto started = NetworkClock::now();
        std::lock_guard<std::mutex> txLock(txMutex);
        if (!net || !net->IsConnected())
            return false;
        const uint32_t header = wire::PacketHeader{.id = packetId}.Encode();
        const size_t payloadSize = body.size() + wire::VarUint32Size(header);
        const size_t contentSize = wire::VarUint32Size(static_cast<uint32_t>(payloadSize)) + payloadSize;
        const auto compression = session::SelectBatchCompression(compressAlgorithm, compressThreshold, contentSize);
        // Send immediately on the caller; no additional queue or batching timer.
        std::vector<uint8_t> content;
        const bool prefixed = compressEnabled && compression == session::BatchCompression::None;
        content.reserve(contentSize + (prefixed ? 1 : 0));
        if (prefixed) content.push_back(static_cast<uint8_t>(compression));
        wire::WriteVarUint32(content, static_cast<uint32_t>(payloadSize));
        wire::WriteVarUint32(content, header);
        content.insert(content.end(), body.begin(), body.end());
        std::vector<uint8_t> batch;
        if (!compressEnabled || prefixed) {
            batch = std::move(content);
        } else {
            std::vector<uint8_t> deflated;
            if (compression == session::BatchCompression::Snappy) {
                SnappyCompress(content, deflated);
            } else if (!RawDeflate(content, deflated)) {
                return false;
            }
            batch.reserve(deflated.size() + 1);
            batch.push_back(static_cast<uint8_t>(compression));
            batch.insert(batch.end(), deflated.begin(), deflated.end());
        }
        if (cipher && cipher->Active()) {
            if (!cipher->EncryptInPlace(batch)) { state = State::Failed; return false; }
        }
        const bool sent = reliable ? net->SendReliable(batch) : net->SendUnreliable(batch);
        if (sent) {
            txPackets++;
            txBytes += body.size();
        }
        transmitLatency.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - started).count());
        return sent;
    }

    void GameSession::PruneChunks(int centerX, int centerZ, int radius) {
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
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
        std::lock_guard<std::mutex> lk(reqMutex);
        // A publisher radius reduction can remove tens of thousands of
        // columns. Sweep each request container once, not once per column.
        std::erase_if(columns, [&](const auto& entry) { return outside(entry.first); });
        seenColumns.EraseOutside(centerX, centerZ, radius);
        chunkLoadOrder.ForgetOutside(centerX, centerZ, radius);
        ForgetColumnRequestsIf(outside, false);
    }

    // Caller holds both chunkCommitMutex and reqMutex. Keep load tickets and
    // actual queued requests in sync; erased requestedSlots alone did not stop
    // the nearest queues from sending stale subchunk requests.
    void GameSession::ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                                bool forgetLoadOrder) {
        if (forgetLoadOrder) chunkLoadOrder.ForgetColumnsIf(discard);
        std::erase_if(chunkChanges, [&](const auto& entry) { return discard(entry.first); });
        const auto inColumn = [&](const std::tuple<int, int, int, int>& key) {
            return discard({std::get<1>(key), std::get<3>(key)});
        };
        std::erase_if(inflight, [&](const auto& entry) { return inColumn(entry.first); });
        std::erase_if(retries, [&](const auto& entry) { return inColumn(entry.first); });
        std::erase_if(requestedSlots, inColumn);
        reqQueue.EraseIf(inColumn);
        reqQueueFar.EraseIf(inColumn);
        std::erase_if(colPending, [&](const auto& entry) {
            return discard({entry.first.first, entry.first.second});
        });
    }

    void GameSession::Update() {
        if (Cancelled()) return;
        if (transferring && std::this_thread::get_id() != transferThreadId)
            return;
        std::unique_lock<std::mutex> updateLock(updateMutex, std::defer_lock);
        if (std::this_thread::get_id() != transferThreadId)
            updateLock.lock();
        if (Cancelled()) return;
        if (javaMode) { UpdateJava(); return; }
        if (transferRequested && !transferring && std::this_thread::get_id() != transferThreadId) {
            BeginTransfer();
            return;
        }
        ExpirePredictions();
        if (state == State::InGame) {
            InvPump();
            UpdateColumnLod();
            if (clientGen)
                FillUnstreamedColumns();
        }
        if (startGameSeen && !initializedSent)
            FinishLoadingIfReady();
        if (initializedSent && spawnPlacementPending && spawnPoseConfirmed) {
            const auto current = GetPose();
            if (current.known && session::TerrainFootprintReady(current.x, current.z, 0.5,
                    [&](int cx, int cz) { return ColumnSettled(cx, cz) && netLevel.ColumnReady(cx, cz); })) {
                spawnPlacementPending = false;
                Log("bedrock", "authoritative spawn placement ready at ({},{},{})", current.x, current.y, current.z);
            }
        }
        if (state == State::InGame && initializedSent && localRadiusLimited)
            SendRequestChunkRadius();
        if (dimAckPending) {
            const auto destination = GetPose();
            const bool local = net && net->IsLocalLoopback();
            // Perlite resumes interactions after the ack. Wait for the
            // destination columns intersecting the player's collision footprint.
            const bool ready = destination.known &&
                session::TerrainFootprintReady(destination.x, destination.z, local ? 0.5 : 16.0,
                    [&](int cx, int cz) {
                        return ColumnSettled(cx, cz) && (!local || netLevel.HasChunk(cx, cz));
                    });
            if (ready || std::chrono::steady_clock::now() - dimAckSince > std::chrono::seconds(4))
                FinishDimensionChange();
        }
        if (!replayMode && state == State::InGame && !transferring && !transferRequested && !diagLostLogged &&
            lastPacketMs.load() != 0 && net && !net->HasLivenessTimeout()) {
            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();

            if (nowMs - lastPacketMs.load() > 120000) {
                diagLostLogged = true;
                std::string why = "The server stopped responding (no data for 2 minutes).";
                {
                    std::lock_guard<std::mutex> lk(disconnectMutex);
                    if (!lastViolation.empty())
                        why += "\nThe server had just reported: " + lastViolation;
                }
                SetDisconnectInfo(-1, why, true);
                lastError = "connection lost";
                state = State::Failed;
                Log("net", "CONNECTION LOST (silence watchdog) {}", why);
            }
        }
        if (!net || state == State::Disconnected || state == State::Failed)
            return;
        if (state == State::InGame && !batchPipelineAttempted && !transferring)
            StartBatchPipeline();
        if (NetworkClock::now() >= nextTransportSample) {
            const auto stats = net->Stats();
            transportPingMs.store(static_cast<float>(stats.rttMs), std::memory_order_relaxed);
            nextTransportSample = NetworkClock::now() + std::chrono::seconds(1);
        }
        if (!net->IsConnected()) {
            // The transport can close immediately after queueing a Bedrock
            // DisconnectPacket. Preserve that explicit reason if present.
            PreparedBatch finalBatch;
            while (NextBatch(finalBatch)) {
                HandleBatch(std::move(finalBatch));
                if (state == State::Failed)
                    return;
            }
            // The decoder may still be preparing the final DisconnectPacket.
            if (batchPipeline.Active() && !batchPipeline.Drained()) return;
            if (!diagLostLogged) {
                diagLostLogged = true;
                const std::string why = net->LastError().empty() ? "transport closed" : net->LastError();
                Log("net", "CONNECTION LOST (transport closed) state={} lastError='{}' transport='{}'",
                    static_cast<int>(state.load()), lastError, why);
                // During a normal transfer, the old connection may close. A
                // failed destination connection still must terminate the join.
                if (state != State::InGame || (!transferring && !transferRequested)) {
                    SetDisconnectInfo(-1, why, true);
                    lastError = "connection lost: " + why;
                    state = State::Failed;
                }
            }
            return;
        }
        {
            auto t = std::chrono::steady_clock::now();
            if (diagAt.time_since_epoch().count() == 0) {
                diagAt = t;
            } else if (t - diagAt >= std::chrono::seconds(5)) {
                diagAt = t;
                uint64_t n = diagPackets;
                bool known;
                {
                    std::lock_guard<std::mutex> lk(timeMutex);
                    known = timeTotal >= 0;
                }
                Log("net", "5s: {} packets (last id {} {}), state={}, time {}, chunks={}",
                    (n - diagPrevPackets), diagLastId.load(), PacketName(diagLastId),
                    static_cast<int>(state.load()), (known ? "known" : "UNKNOWN"), chunksReceived.load());
                const auto stats = net->Stats();
                const auto queue = receiveLatency.Read(), codec = codecLatency.Read(), dispatch = dispatchLatency.Read();
                LatencySamples txSnapshot;
                { std::unique_lock lock(txMutex, std::try_to_lock);
                  if (lock.owns_lock()) txSnapshot = transmitLatency; }
                const auto tx = txSnapshot.Read();
                Log("net-latency", "rtt={}ms jitter={}ms route={} mtu={} retransmits={} sendQueued={} receiveQueued={} preparedQueued={} async={}",
                    stats.rttMs, stats.jitterMs, stats.route, stats.mtu, stats.retransmits,
                    stats.bufferedSendBytes, stats.bufferedReceiveBytes, batchPipeline.PendingBytes(), batchPipeline.Active() && !batchPipeline.Drained());
                Log("net-latency", "arrival-to-dispatch p50/p95/p99={}/{}/{}ms n={} codec={}/{}/{}ms dispatch={}/{}/{}ms tx={}/{}/{}ms",
                    queue.p50, queue.p95, queue.p99, queue.count, codec.p50, codec.p95, codec.p99,
                    dispatch.p50, dispatch.p95, dispatch.p99, tx.p50, tx.p95, tx.p99);
                diagPrevPackets = n;
                const uint64_t other = otherSubClientPackets.load(std::memory_order_relaxed);
                if (other != diagPrevOtherSubClientPackets) {
                    Log("net", "sub-client routing: ignored {} packets for unsupported sub-clients ({} total)",
                        other - diagPrevOtherSubClientPackets, other);
                    diagPrevOtherSubClientPackets = other;
                }
                std::map<uint32_t, uint64_t> counts;
                {
                    std::lock_guard<std::mutex> lk(idCountMutex);
                    counts = idCounts;
                }
                std::string line;
                for (const auto& [pid, c] : counts)
                    line += " " + std::string(PacketName(pid)) + "=" + std::to_string(c);
                Log("net", "totals by packet:{}", line);
                Log("net", "latency requests={} replies={} failed={} txPackets={} initialized={}",
                    latencyRequests.load(), latencyReplies.load(), latencyReplyFailures.load(),
                    txPackets.load(), initializedSent.load());
            }
        }
        PreparedBatch msg;
        const auto receiveStart = std::chrono::steady_clock::now();
        int handled = 0;
        const auto receiveBudget = std::chrono::milliseconds(
            !Initialized() ? 12 : (batchPipeline.PendingCount() >= 32 || batchPipeline.PendingBytes() >= 1024 * 1024 ? 8 : 4));
        while (!Cancelled() && NextBatch(msg)) {
            HandleBatch(std::move(msg));
            if (state == State::Failed)
                return;
            ++handled;
            if (std::chrono::steady_clock::now() - receiveStart > receiveBudget) {
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("net", "receive budget reached batches={} afterAuthTick={}", handled, LastAuthTick());
                break;
            }
        }
        if (state == State::ResourcePacks) {
            const auto again = packs.Tick();
            if (again.step == PackDownloader::Step::Failed) {
                lastError = "resource pack download failed: " + again.message;
                state = State::Failed;
            } else if (again.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : again.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = again.packId, .chunkIndex = index}))
                        Log("packs", "could not send retry for chunk {} of {}", index, again.packId);
            }
        }
    }

    void GameSession::StartBatchPipeline() {
        batchPipelineAttempted = true;
        // NetherNet is already transport-encrypted. Keep the ordered codec
        // barriers for settings, handshake, transfer and disconnect.
        if (!net || replayMode || !compressEnabled || cipher || !net->SupportsReceiveWait()) return;
        if (batchPipeline.Start(*net, [](ReceivedBatch&& incoming) {
                constexpr uint32_t barriers[] = {proto::NetworkSettingsPacket::kId,
                    proto::ServerToClientHandshakePacket::kId, proto::TransferPacket::kId,
                    proto::DisconnectPacket::kId};
                return Prepare(std::move(incoming), nullptr, true, barriers);
            }))
            Log("net", "ordered asynchronous receive codec enabled");
    }

    void GameSession::StopBatchPipeline() {
        batchPipeline.Stop();
        transportPingMs = -1.0f;
    }

    bool GameSession::NextBatch(PreparedBatch& out) {
        if (batchPipeline.Active()) {
            if (batchPipeline.PopOrDecode(*net, out)) return true;
            if (!batchPipeline.Drained()) return false;
            // After a barrier, the worker cannot consume any more bytes.
            // Join it only on teardown: the frame must not wait for its
            // receive-wait timeout.
        }
        ReceivedBatch received;
        if (!net || !net->TryReceiveTimed(received)) return false;
        out = Prepare(std::move(received), cipher.get(), compressEnabled);
        out.ready = NetworkClock::now();
        return true;
    }

    void GameSession::HandleBatch(PreparedBatch batch) {
        if (Cancelled()) return;
        const auto dispatchStarted = NetworkClock::now();
        if (batch.received != NetworkClock::time_point{})
            receiveLatency.Add(std::chrono::duration<double, std::milli>(dispatchStarted - batch.received).count());
        if (batch.decoding != NetworkClock::time_point{} && batch.ready >= batch.decoding)
            codecLatency.Add(std::chrono::duration<double, std::milli>(batch.ready - batch.decoding).count());
        struct DispatchTimer {
            LatencySamples& samples;
            NetworkClock::time_point start;
            ~DispatchTimer() { samples.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - start).count()); }
        } timer{dispatchLatency, dispatchStarted};
        if (!batch.error.empty()) {
            lastError = std::move(batch.error);
            state = State::Failed;
            return;
        }
        rxWireBytes += batch.wireBytes;
        if (batch.bytes.size() == batch.offset) return;
        wire::Reader r(batch.bytes.data() + batch.offset, batch.bytes.size() - batch.offset);
        for (;;) {
            wire::FramedPacket packet;
            const auto result = wire::ReadFramedPacket(r, packet);
            if (result == wire::PacketReadResult::End) return;
            if (result != wire::PacketReadResult::Packet) {
                lastError = result == wire::PacketReadResult::TruncatedBatch
                    ? "truncated batch" : "truncated packet header";
                state = State::Failed;
                return;
            }
            if (!packet.header.ForPrimaryClient()) {
                otherSubClientPackets.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            const std::vector<uint8_t> body(packet.body.begin(), packet.body.end());
            if (Cancelled()) return;
            OnGamePacket(packet.header.id, body);
            if (Cancelled() || state == State::Failed) return;
        }
    }

    void GameSession::RecordLocalActor(uint64_t id, bool removed, const entity::LocalActor& actor) {
        if (!tapActive.load(std::memory_order_acquire)) return;
        const auto data = entity::EncodeLocalActor(id, removed, actor);
        std::lock_guard lock(tapMutex);
        if (recordTap) recordTap(0, entity::kLocalActorRecord, data);
    }

    void GameSession::InjectIncoming(uint32_t id, const std::vector<uint8_t>& body) {
        if (id != entity::kLocalActorRecord) { OnGamePacket(id, body, true); return; }
        if (!IsReplay()) return;
        uint64_t actorId = 0; bool removed = false; entity::LocalActor actor;
        if (!entity::DecodeLocalActor(body, actorId, removed, actor)) return;
        std::lock_guard lock(localActorMutex);
        if (removed) { entities.RemoveLocalActor(actorId); localActors.erase(actorId); }
        else if ((localActors.contains(actorId) || localActors.size() < entity::kLocalActorLimit) &&
                 entities.UpsertLocalActor(actorId, actor)) localActors[actorId] = {"", std::move(actor)};
    }

    uint64_t GameSession::SpawnLocalActor(const std::string& owner, const entity::LocalActor& actor) {
        if (owner.empty() || !entity::ValidLocalActor(actor) || GetState() != State::InGame) return 0;
        std::lock_guard lock(localActorMutex);
        if (localActors.size() >= entity::kLocalActorLimit) return 0;
        static std::atomic<uint64_t> next{entity::kLocalActorIdBase};
        for (int attempt = 0; attempt < 1024; ++attempt) {
            const uint64_t id = next.fetch_add(1);
            if (!entity::IsLocalActorId(id)) return 0;
            if (id == GetRuntimeId() || localActors.contains(id)) continue;
            if (!entities.UpsertLocalActor(id, actor)) continue;
            localActors.emplace(id, OwnedLocalActor{owner, actor});
            RecordLocalActor(id, false, actor);
            return id;
        }
        return 0;
    }
    bool GameSession::UpdateLocalActor(const std::string& owner, uint64_t id, const entity::LocalActor& actor) {
        if (!entity::ValidLocalActor(actor)) return false;
        std::lock_guard lock(localActorMutex);
        auto it = localActors.find(id);
        if (it == localActors.end() || it->second.owner != owner || owner.empty() || !entities.UpsertLocalActor(id, actor)) return false;
        it->second.actor = actor; RecordLocalActor(id, false, actor); return true;
    }
    bool GameSession::RemoveLocalActor(const std::string& owner, uint64_t id) {
        std::lock_guard lock(localActorMutex);
        auto it = localActors.find(id);
        if (it == localActors.end() || it->second.owner != owner || owner.empty()) return false;
        entities.RemoveLocalActor(id); localActors.erase(it); RecordLocalActor(id, true); return true;
    }
    std::vector<std::pair<uint64_t, entity::LocalActor>> GameSession::LocalActors(const std::string& owner) const {
        std::lock_guard lock(localActorMutex);
        std::vector<std::pair<uint64_t, entity::LocalActor>> out;
        for (const auto& [id, a] : localActors) if (!owner.empty() && a.owner == owner) out.emplace_back(id, a.actor);
        return out;
    }
    std::optional<entity::LocalActor> GameSession::FindLocalActor(const std::string& owner, uint64_t id) const {
        std::lock_guard lock(localActorMutex);
        const auto it=localActors.find(id);
        if(owner.empty() || it==localActors.end() || it->second.owner!=owner) return std::nullopt;
        return it->second.actor;
    }
    void GameSession::SweepLocalActors(const std::set<std::string>& running) {
        std::lock_guard lock(localActorMutex);
        for (auto it = localActors.begin(); it != localActors.end();) {
            if (it->second.owner.empty() || running.contains(it->second.owner)) { ++it; continue; }
            entities.RemoveLocalActor(it->first); RecordLocalActor(it->first, true); it = localActors.erase(it);
        }
    }
    void GameSession::ClearLocalActors() {
        std::lock_guard lock(localActorMutex);
        for (const auto& [id, actor] : localActors) { entities.RemoveLocalActor(id); RecordLocalActor(id, true); }
        localActors.clear();
    }

    void GameSession::OnGamePacket(uint32_t id, const std::vector<uint8_t>& body, bool injected) {
        if (Cancelled()) return;
        const net::context::Settings codec = PacketCodecSettings();
        const net::context::ScopedSettings codecScope(codec);
        diagPackets++;
        rxBytes += body.size();
        diagLastId = id;
        lastPacketMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
        {
            std::lock_guard<std::mutex> lk(idCountMutex);
            idCounts[id]++;
        }
        if (onPacket)
            onPacket(id, body);
        if (tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(tapMutex);
            if (recordTap)
                recordTap(injected ? 2 : 0, id, body);
        }
        if (dropActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(dropMutex);
            if (std::ranges::find(dropped, id) != dropped.end())
                return;
        }
        {
            static int dumped = 0;
            if (dumped < 12) {
                dumped++;
                static const char* hx = "0123456789abcdef";
                std::string h;
                for (size_t i = 0; i < body.size() && i < 64; i++) {
                    h += hx[body[i] >> 4];
                    h += hx[body[i] & 15];
                }
                Log("net", "packet #{} id {} len {} hex {}", dumped, id, body.size(), h);
            }
        }
        {
            static std::set<uint32_t> seen;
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
                Log("chunk", "cancelled reentrant world-reading packet {} from the chunk worker", PacketName(id));
                return;
            }
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            dispatcher.Dispatch(id, body.data(), body.size());
            return;
        }
        dispatcher.Dispatch(id, body.data(), body.size());
    }

    bool GameSession::SendRequestNetworkSettings() {
        proto::RequestNetworkSettingsPacket request;
        request.clientProtocol = serverProtocol;
        return Send(request);
    }

    bool GameSession::SendLogin() {
        std::string error;
        const bool useOnlineIdentity = !onlineCreds.multiplayerToken.empty();
        const auto login = BuildOfflineLogin(
            serverProtocol, playerName, gameVersion, serverAddress, *identity, maxViewDistance, skin,
            useOnlineIdentity ? &onlineCreds : nullptr, friendLease ? friendLease->nonce : std::string(), error);
        if (!login) {
            lastError = "login build failed: " + error;
            return false;
        }
        Log("bedrock", "sending Login (protocol {})", serverProtocol.load());
        return Send(*login);
    }

    bool
    GameSession::SendResourcePackResponse(proto::ResourcePackClientResponsePacketResponseStatus status) {
        using Status = proto::ResourcePackClientResponsePacketResponseStatus;
        const char* name = "resourcepackstackfinished";
        switch (status) {
        case Status::Refused:
            name = "cancel";
            break;
        case Status::SendPacks:
            name = "downloading";
            break;
        case Status::HaveAllPacks:
            name = "downloadingfinished";
            break;
        default:
            break;
        }
        Log("bedrock", "ResourcePackClientResponse {}", static_cast<int>(status));
        proto::ResourcePackClientResponsePacket p;
        p.responseStatus = status;
        p.responseStatusName = name;
        return Send(p);
    }

    void GameSession::FinishLoadingIfReady() {
        const auto now = std::chrono::steady_clock::now();
        const auto current = GetPose();
        const bool allowPublisher = spawnSeen && !repeatSpawn && !spawnPoseConfirmed && !dimAckPending &&
            net && !net->IsLocalLoopback() && now - spawnAt >= std::chrono::seconds(1);
        const auto ready = session::SelectSpawnTerrain(current.x, current.z, current.known, allowPublisher,
            viewCenterChunk[0], viewCenterChunk[1], viewRadiusChunks,
            [&](int cx, int cz) { return ColumnSettled(cx, cz) && netLevel.ColumnReady(cx, cz); });
        if (ready == session::SpawnTerrain::Wait) return;
        // Some older proxies omit PlayerSpawn; tolerate that only after terrain actually exists.
        if (!spawnSeen && now - startGameAt <= std::chrono::seconds(8)) return;
        // The initial StartGame starts a loading screen. A subsequent
        // PlayerSpawn on the same connection does not necessarily do so.
        if (!repeatSpawn) SendLoadingScreen(false);
        const bool publisher = ready == session::SpawnTerrain::Publisher;
        // The ACK carries only the runtime ID. Keep movement and the loading
        // screen gated until the actual server position is delivered and loaded.
        spawnPlacementPending = publisher;
        if (SendSetLocalPlayerAsInitialized()) {
            repeatSpawn = false;
            if (publisher)
                Log("bedrock", "initialization ACK at streamed publisher column ({},{}); waiting for authoritative player placement",
                    viewCenterChunk[0].load(), viewCenterChunk[1].load());
        } else {
            spawnPlacementPending = false;
        }
    }

    bool GameSession::SendClientCacheStatus() {
        return Send(proto::ClientCacheStatusPacket{.enabled = BlobCache::Instance().Usable()});
    }

    bool GameSession::SendRequestChunkRadius() {
        proto::RequestChunkRadiusPacket p;
        const int requested = chunkRadius;
        p.chunkRadius = session::RequestedStreamingRadius(requested, net && net->IsLocalLoopback(),
                                                          initializedSent.load());
        p.maxRadius = std::max(requested, maxViewDistance);
        Log("bedrock", "RequestChunkRadius {}", p.chunkRadius);
        if (!Send(p))
            return false;
        localRadiusLimited = p.chunkRadius < requested;
        return true;
    }

    bool GameSession::SendSetLocalPlayerAsInitialized() {
        if (runtimeId == 0)
            return false;
        proto::SetLocalPlayerAsInitializedPacket p;
        p.runtimeEntityId = runtimeId;
        Log("bedrock", "SetLocalPlayerAsInitialized");
        if (!Send(p))
            return false;
        initializedSent = true;
        return true;
    }

    bool GameSession::SendLoadingScreen(bool start, std::optional<uint32_t> id) {
        proto::ServerboundLoadingScreenPacket p;
        p.type = start ? 1 : 2;
        p.loadingScreenId = id;
        return Send(p);
    }

    void GameSession::BeginTransfer() {
        transferRequested = false;
        if (Cancelled()) return;
        if (transferThread.joinable())
            transferThread.join();
        transferring = true;
        transferThreadId = std::thread::id();
        const std::string host = transferHost;
        const uint16_t port = transferPort;
        transferThread = std::thread([this, host, port] {
            transferThreadId = std::this_thread::get_id();
            Log("bedrock", "transferring to {}:{}", host, port);
            if (Cancelled()) { transferring = false; return; }
            ResetForTransfer();
            bool connected = ConnectImpl(host, port, true);
            if (!connected && !friendLease &&
                session::ShouldRetryLoginProtocol(serverProtocol.load(), protocolOverride,
                                                     !Cancelled() && loginRejectedAsOutdated)) {
                Log("bedrock", "destination rejected protocol {} as outdated; reconnecting once with {}",
                    serverProtocol.load(), kBedrockProtocol);
                // Use a fresh transport, compressor and cipher. Keep the existing
                // authenticated identity; the selected codec and both login version
                // fields are set together before RequestNetworkSettings is sent.
                ResetForTransfer();
                connected = ConnectImpl(host, port, true, true);
            }
            if (!connected)
                Log("bedrock", "transfer failed: {}", lastError);
            else
                Log("bedrock", "transfer complete");
            transferring = false;
        });
        while (transferThreadId == std::thread::id())
            std::this_thread::yield();
    }

    void GameSession::ResetForTransfer() {
        StopBatchPipeline();
        { std::lock_guard<std::mutex> lk(scriptMutex); scriptMessages.Clear(); }
        grantedRadius.store(0);
        viewRadiusChunks = 0;
        {
            std::lock_guard<std::mutex> lk(txMutex);
            if (net)
                net->Disconnect();
        }
        ResetWorldForDimension();
        entities.Clear();
        compressEnabled = false;
        cacheStatusSent = false;
        packsCompletedSent = false;
        radiusSent = false;
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
        initializedSent = false;
        gotSpawn = false;
        runtimeId = 0;
        uniqueId = 0;
        ResetPlayerState();
        pose = PlayerPose{};
        haveLastAuthPos = false;
        haveStartPos = false;
        ResetMovementProtocolState();
        dimAckPending = false;
        diagLostLogged = false;
        chunksReceived = 0;
        state = State::Connecting;
    }

    void GameSession::DropFormsForWorldChange() {
        {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            pendingForms.clear();
            signForms.clear();
            pendingDdui.clear();
            openDdui.clear();
            dduiState.Clear();
        }
        formClosed = true;
    }

    void GameSession::ResetWorldForDimension() {
        ClearLocalActors();
        viewRadiusChunks = 0;
        std::lock_guard commitLock(chunkCommitMutex);
        DropFormsForWorldChange();
        CancelQueuedChunkWork();
        netLevel.Clear();
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        chunkChanges.clear();
        blockEntities.Clear();
        {
            std::lock_guard<std::mutex> blk(blobMutex);
            blobWaits.clear();
            blobWaiters.clear();
        }
        std::lock_guard<std::mutex> lk(reqMutex);
        seenColumns.clear();
        requestedSlots.clear();
        colPending.clear();
        reqQueue = {};
        reqQueueFar = {};
        columns.clear();
        lodScanCentre[0] = lodScanCentre[1] = INT32_MIN;
        inflight.clear();
        retries.clear();
    }

    void GameSession::NoteHurt() {
        const auto now = std::chrono::steady_clock::now();
        {
            std::lock_guard lock(hurtMutex);
            lastHurtAt = now;
            const bool recentKnock = knockAt.time_since_epoch().count() != 0 &&
                                     now - knockAt < std::chrono::milliseconds(150);
            hurtSource.known = recentKnock;
            hurtSource.dx = recentKnock ? -knockX : 0.0f;
            hurtSource.dz = recentKnock ? -knockZ : 0.0f;
            hurtSource.serial++;
        }
        hurtCounter++;
    }

    void GameSession::NoteKnockback(float vx, float vz) {
        if (std::hypot(vx, vz) <= 1.0e-6f)
            return;
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(hurtMutex);
        knockX = vx;
        knockZ = vz;
        knockAt = now;
        if (lastHurtAt.time_since_epoch().count() != 0 && now - lastHurtAt < std::chrono::milliseconds(150)) {
            hurtSource.known = true;
            hurtSource.dx = -vx;
            hurtSource.dz = -vz;
            hurtSource.serial++;
        }
    }

    void GameSession::FinishDimensionChange() {
        if (!dimAckPending.exchange(false))
            return;
        Log("bedrock", "dimension {} loaded, acknowledging", dimensionId.load());
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG")) {
            const auto current = GetPose();
            const bool settled = ColumnSettled(static_cast<int>(std::floor(current.x)) >> 4,
                                               static_cast<int>(std::floor(current.z)) >> 4);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - dimAckSince)
                                     .count();
            Log("bedrock", "dimension_ack afterAuthTick={} elapsedMs={} columnSettled={} pos=({},{},{})",
                LastAuthTick(), elapsed, settled, current.x, current.y, current.z);
        }
        SendPlayerAction(static_cast<uint32_t>(proto::Action::DimensionChangeAck), 0, 0, 0, 0);
        SendLoadingScreen(false, dimLoadingId);
    }

    bool GameSession::SendPlayerAuthInput() {
        return SendPlayerAuthInputWithFlags({}, pose.pitch, pose.yaw);
    }

    void GameSession::ResetMovementProtocolState() {
        std::lock_guard lock(pendingInputMutex);
        ++movementInputEpoch;
        pendingInputFlags.clear();
        pendingBlockActions.clear();
        blockActionGroup = 0;
        pendingTeleportAck = false;
        pendingTeleportSerial = 0;
        initializedSent = false;
        spawnPlacementPending = false;
        spawnPoseConfirmed = false;
        authTick = 0;
        haveLastAuthPos = false;
        movePacketsSent = 0;
        predictionSyncCountdown = -1;
    }

    void GameSession::QueueTeleportAcknowledgment() {
        std::lock_guard lock(pendingInputMutex);
        pendingTeleportAck = true;
        ++pendingTeleportSerial;
    }

    bool GameSession::SendPlayerAuthInputWithFlags(const std::vector<uint32_t>& flags, float pitchOverride,
                                                      float yawOverride, uint32_t action, int bx, int by,
                                                      int bz, int face) {
        if (!pose.known)
            return false;
        MoveInput in;
        in.flags = flags;
        in.yaw = yawOverride;
        in.pitch = pitchOverride;
        in.position[0] = pose.x;
        in.position[1] = pose.y;
        in.position[2] = pose.z;
        auto has = [&](uint32_t id) { return std::ranges::find(flags, id) != flags.end(); };
        in.moveX = (has(InputFlag::Left) ? 1.0f : 0.0f) - (has(InputFlag::Right) ? 1.0f : 0.0f);
        in.moveZ = (has(InputFlag::Up) ? 1.0f : 0.0f) - (has(InputFlag::Down) ? 1.0f : 0.0f);
        if (haveLastAuthPos) {
            in.delta[0] = pose.x - lastAuthPos[0];
            in.delta[1] = pose.y - lastAuthPos[1];
            in.delta[2] = pose.z - lastAuthPos[2];
        }
        in.hasDelta = true;
        if (action != UINT32_MAX) {
            in.hasBlockAction = true;
            in.blockAction = {action, bx, by, bz, face};
        }
        return SendMoveInput(in);
    }

    bool GameSession::SendMoveInput(const MoveInput& input) {
        if (javaMode) return SendJavaMove(input);
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        if (!Initialized() || !movement::ValidMoveInput(input))
            return false;

        std::vector<uint32_t> inputFlags;
        inputFlags.reserve(input.flags.size() + 3);
        auto add = [&](uint32_t id) {
            if (std::ranges::find(inputFlags, id) == inputFlags.end())
                inputFlags.push_back(id);
        };
        for (uint32_t id : input.flags)
            if (id <= 65)
                add(id);

        std::vector<BlockActionData> actions;
        if (input.hasBlockAction)
            actions.push_back(input.blockAction);
        size_t pendingFlagCount = 0, pendingActionCount = 0;
        uint64_t inputEpoch = 0, teleportSerial = 0;
        bool acknowledgeTeleport = false;
        {
            std::lock_guard lock(pendingInputMutex);
            inputEpoch = movementInputEpoch;
            pendingFlagCount = pendingInputFlags.size();
            for (uint32_t id : pendingInputFlags)
                add(id);
            acknowledgeTeleport = pendingTeleportAck;
            teleportSerial = pendingTeleportSerial;
            if (acknowledgeTeleport)
                add(InputFlag::HandledTeleport);
            if (!pendingBlockActions.empty()) {
                const uint32_t group = pendingBlockActions.front().group;
                for (const auto& action : pendingBlockActions) {
                    if (action.group != group)
                        break;
                    actions.push_back(action);
                    ++pendingActionCount;
                }
            }
        }
        const bool hasAction = !actions.empty();
        if (hasAction)
            add(InputFlag::PerformBlockActions);

        if (input.predictedVehicle)
            add(static_cast<uint32_t>(proto::InputData::ClientPredictedVehicle));

        float mx = input.moveX, mz = input.moveZ;
        const float mlen = std::sqrt(mx * mx + mz * mz);
        if (mlen > 1.0f) {
            mx /= mlen;
            mz /= mlen;
        }

        constexpr float kPi = 3.14159265358979323846f;
        const float yaw = input.yaw * (kPi / 180.0f);
        const float pitch = input.pitch * (kPi / 180.0f);
        const float cp = std::cos(pitch);

        PlayerAuthInputPacket f;
        f.pitch = input.pitch;
        f.yaw = input.yaw;
        f.position = {input.position[0], input.position[1] + input.eyeHeight, input.position[2]};
        f.moveVector = {mx, mz};
        f.headYaw = input.yaw;
        f.inputData.reserve(inputFlags.size());
        for (uint32_t id : inputFlags)
            f.inputData.push_back(static_cast<proto::InputData>(id));
        f.inputMode = static_cast<proto::PlayerAuthInputPacketInputMode>(input.device);
        f.playMode = proto::PlayerAuthInputPacketPlayMode::Normal;
        f.interactionModel = static_cast<proto::PlayerAuthInputPacketInteractionModel>(input.interaction);
        f.interactRotation = {input.pitch, input.yaw};
        f.tick = authTick + 1;
        f.delta = {input.delta[0], input.delta[1], input.delta[2]};
        if (hasAction) {
            std::vector<proto::PlayerAuthInputPacketBlockActionEntry> entries;
            entries.reserve(actions.size());
            for (const BlockActionData& action : actions) {
                proto::PlayerAuthInputPacketBlockActionEntry entry;
                entry.action = static_cast<proto::Action>(action.action);
                entry.position = {action.x, action.y, action.z};
                entry.face = action.face;
                entries.push_back(entry);
            }
            f.blockAction = std::move(entries);
        }
        if (input.predictedVehicle) {
            f.vehicleRotation = proto::Vec2F{(*input.vehicleRotation)[0], (*input.vehicleRotation)[1]};
            f.predictedVehicle = *input.predictedVehicle;
        }
        f.analogueMoveVector = {input.analogX, input.analogZ};
        if (input.cameraOrientation) {
            const auto& direction = *input.cameraOrientation;
            f.cameraOrientation = {direction[0], direction[1], direction[2]};
        } else {
            f.cameraOrientation = {-std::sin(yaw) * cp, -std::sin(pitch), std::cos(yaw) * cp};
        }
        {
            float rx = input.rawX, rz = input.rawZ;
            const float rl = rx * rx + rz * rz;
            if (rl > 1.0f) {
                const float inv = 1.0f / std::sqrt(rl);
                rx *= inv;
                rz *= inv;
            }
            f.rawMoveVector = {rx, rz};
        }
        std::vector<uint8_t> body;
        if (!net::EncodeChecked(f, body)) {
            Log("net", "refusing to send malformed PlayerAuthInput");
            return false;
        }
        // Ticks identify simulated frames, including frames whose transport
        // fails. Pending acknowledgments/actions belong to accepted sends.
        authTick = f.tick;
        if (!Transmit(PlayerAuthInputPacket::kId, body, true))
            return false;
        {
            std::lock_guard lock(pendingInputMutex);
            if (inputEpoch != movementInputEpoch)
                return false;
            pendingInputFlags.erase(pendingInputFlags.begin(),
                                    pendingInputFlags.begin() + pendingFlagCount);
            for (size_t i = 0; i < pendingActionCount; ++i)
                pendingBlockActions.pop_front();
            if (acknowledgeTeleport && teleportSerial == pendingTeleportSerial)
                pendingTeleportAck = false;
            std::copy(std::begin(input.position), std::end(input.position), std::begin(lastAuthPos));
            lastAuthHead[0] = f.position.x;
            lastAuthHead[1] = f.position.y;
            lastAuthHead[2] = f.position.z;
            haveLastAuthPos = true;
        }
        if (movePacketsSent < 3 || movePacketsSent % 200 == 0)
            Log("move", "input #{} tick={} eye=({},{},{}) move=({},{}) flags={}", movePacketsSent, f.tick,
                f.position.x, f.position.y, f.position.z, f.moveVector.x, f.moveVector.z, f.inputData.size());
        movePacketsSent++;
        if (predictionSyncCountdown > 0)
            --predictionSyncCountdown;
        if (predictionSyncCountdown == 0 && SendPredictionSync())
            predictionSyncCountdown = -1;
        return true;
    }

    bool GameSession::SendPredictionSync() {
        proto::ClientMovementPredictionSyncPacket p;
        {
            std::lock_guard lk(attrMutex);
            const auto value = [&](const char* name, float fallback, bool required, bool& ok) {
                const auto it = ownAttributes.find(name);
                if (it == ownAttributes.end() || !std::isfinite(it->second)) {
                    if (required)
                        ok = false;
                    return fallback;
                }
                return it->second;
            };
            bool ok = true;
            p.movementSpeed = value("minecraft:movement", 0.0f, true, ok);
            p.underwaterMovementSpeed = value("minecraft:underwater_movement", 0.0f, true, ok);
            p.lavaMovementSpeed = value("minecraft:lava_movement", 0.0f, true, ok);
            p.jumpStrength = value("minecraft:horse.jump_strength", 0.0f, true, ok);
            p.health = value("minecraft:health", 0.0f, true, ok);
            p.hunger = value("minecraft:player.hunger", 0.0f, true, ok);
            p.unknownAttribute1 = value("minecraft:friction_modifier", 1.0f, false, ok);
            p.unknownAttribute2 = value("minecraft:bounciness", 0.0f, false, ok);
            p.unknownAttribute3 = value("minecraft:air_drag_modifier", 1.0f, false, ok);
            if (!ok)
                return false;
            p.dataFlags = ownFlagWords;
            p.boundingBox.scale = ownScale;
            p.boundingBox.width = ownWidth;
            p.boundingBox.height = ownHeight;
        }
        p.entityUniqueId = uniqueId;
        p.isFlying = flying;
        Log("move", "prediction sync");
        return Send(p);
    }

    bool GameSession::SendPlayerAuthInputBlockAction(uint32_t action, int bx, int by, int bz, int face) {
        if(javaMode)return SendJavaDig(action,bx,by,bz,face);
        if (!serverAuthBreaking.load()) {
            if (action == 26 || action == 27)
                return true;
            proto::PlayerActionPacket a;
            a.runtimeEntityId = runtimeId;
            a.action = static_cast<proto::Action>(action);
            a.position = {bx, by, bz};
            a.resultPosition = {0, 0, 0};
            a.face = face;
            const bool ok = Send(a);
            if (action == 2) {
                proto::InventoryTransactionPacket t;
                t.transaction.transactionType = proto::TransactionTransactionType::ItemUse;
                proto::TransactionUseItem u;
                int selected = 0;
                {
                    std::lock_guard lock(statusMutex);
                    selected = std::clamp(inventory.selected, 0, 8);
                    u.heldItem = inventoryRaw[selected];
                }
                u.actionType = proto::TransactionUseItemActionType::BreakBlock;
                u.triggerType = proto::TransactionUseItemTriggerType::PlayerInput;
                u.blockPosition = {bx, by, bz};
                u.face = static_cast<uint8_t>(face);
                u.hotbarSlot = selected;
                u.hand = proto::TransactionUseItemHand::MainHand;
                u.playerPos = {lastAuthPos[0], lastAuthPos[1] + 1.62f, lastAuthPos[2]};
                u.clickPos = {0.5f, 0.5f, 0.5f};
                bool loaded = false;
                const uint16_t id = netLevel.GetBlock(bx, by, bz, loaded);
                u.blockRuntimeId = loaded ? static_cast<uint32_t>(BlockPalette::Instance().RuntimeId(id)) : 0;
                u.clientPrediction = proto::TransactionUseItemClientPrediction::Success;
                t.transaction.transactionData = u;
                Send(t);
            }
            return ok;
        }
        {
            std::lock_guard lock(pendingInputMutex);
            if (pendingBlockActions.size() < 64)
                pendingBlockActions.push_back({action, bx, by, bz, face, blockActionGroup});
        }
        return true;
    }

    void GameSession::QueueServerMotion(ServerMotion motion) {
        if (motion.poseChanged && !javaMode) {
            motion.pos[0] = pose.x;
            motion.pos[1] = pose.y;
            motion.pos[2] = pose.z;
        }
        serverMotions.push_back(motion);
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
            Log("move", "queued_motion depth={} teleport={} correction={} stamped={} tick={} ground={}",
                serverMotions.size(), motion.teleport, motion.correction, motion.stampedVelocity, motion.tick,
                motion.onGround);
    }

    bool GameSession::TakeServerMotion(ServerMotion& out) {
        if (serverMotions.empty())
            return false;
        out = serverMotions.front();
        serverMotions.pop_front();
        return true;
    }

    bool GameSession::TakeVehicleCorrection(VehicleCorrection& out) {
        std::lock_guard lock(vehicleCorrectionMutex);
        if (vehicleCorrections.empty())
            return false;
        out = vehicleCorrections.front();
        vehicleCorrections.pop_front();
        return true;
    }

    void GameSession::PushChat(const std::string& line) {
        std::lock_guard lock(chatMutex);
        if (chatInbox.size() < 256)
            chatInbox.push_back({line,{}});
    }

    void GameSession::PushSound(SoundRequest request) {
        std::lock_guard lock(soundMutex);
        if (soundInbox.size() < 256)
            soundInbox.push_back(std::move(request));
    }

    std::vector<GameSession::SoundRequest> GameSession::TakeSounds() {
        std::lock_guard lock(soundMutex);
        std::vector<SoundRequest> out;
        out.swap(soundInbox);
        return out;
    }

    void GameSession::PushParticle(ParticleEvent event) {
        std::lock_guard lock(particleMutex);
        if (particleInbox.size() < 512)
            particleInbox.push_back(std::move(event));
    }

    std::vector<GameSession::ParticleEvent> GameSession::TakeParticles() {
        std::lock_guard lock(particleMutex);
        std::vector<ParticleEvent> out;
        out.swap(particleInbox);
        return out;
    }

    void GameSession::PushJavaChat(java::RichChat line) {
        std::lock_guard lock(chatMutex);
        if(chatInbox.size()<256)chatInbox.push_back(std::move(line));
    }
    std::vector<java::RichChat> GameSession::TakeChat() {
        std::lock_guard lock(chatMutex);
        std::vector<java::RichChat> out;
        out.swap(chatInbox);
        return out;
    }

    bool GameSession::SendChat(const std::string& message) {
        if (javaMode) {
            const auto text = java::OutgoingChat(message);
            if (!text) return false;
            java::Writer p; p.String(*text); return SendJava(0x01,p);
        }
        proto::TextPacket p;
        p.category = proto::TextPacketCategory::Authored;
        p.type = proto::TextPacketType::Chat;
        p.sourceName = playerName;
        p.message = message;
        Log("bedrock", "chat> {}", message);
        return Send(p);
    }

    bool GameSession::SendLatencyReply(uint64_t timestamp) {
        proto::NetworkStackLatencyPacket p;
        // The native reader converts milliseconds to nanoseconds in an unsigned
        // 64-bit value. The reply writes that value and keeps the server flag.
        p.timestamp = timestamp * uint64_t{1'000'000};
        p.needsResponse = 1;
        ++latencyRequests;
        if (Send(p)) {
            ++latencyReplies;
            return true;
        }
        ++latencyReplyFailures;
        return false;
    }

    bool GameSession::SendScriptMessage(const std::string& id, const std::string& data) {
        if(javaMode){if(!id.starts_with("perlin:")||id.size()<=7||id.size()>20||data.size()>32767)return false;
            java::Writer msg;msg.String(id);msg.Raw(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(data.data()),data.size()));return SendJava(0x17,msg);}
        proto::ScriptMessagePacket p;
        p.messageId = id;
        p.data = data;
        return Send(p);
    }

    bool GameSession::SendCommand(const std::string& command) {
        if (javaMode) return SendChat(command.starts_with('/')?command:"/"+command);
        proto::CommandRequestPacket p;
        p.command = !command.empty() && command[0] == '/' ? command : "/" + command;
        p.origin.type = "player";
        p.origin.uuid = net::RandomUuidV4();
        p.origin.requestId = std::string();
        p.origin.playerEntityId = 0;
        p.internal = false;
        p.version = "latest";
        Log("bedrock", "command> {}", command);
        return Send(p);
    }

    bool GameSession::SendSettingsCommand(const std::string& command) {
        proto::SettingsCommandPacket p;
        p.commandLine = !command.empty() && command[0] == '/' ? command : "/" + command;
        p.suppressOutput = false;
        Log("bedrock", "settings command> {}", command);
        return Send(p);
    }

    bool GameSession::SendSkinUpdate() {
        if (!skin.hasSkin() && !skin.hasCape())
            return false;
        proto::PlayerSkinPacket p;
        std::string hex;
        for (char c : playerUuid)
            if (c != '-')
                hex += c;
        for (size_t i = 0; i < 16 && i * 2 + 1 < hex.size(); i++)
            p.uuid.bytes[i] = static_cast<uint8_t>(std::stoi(hex.substr(i * 2, 2), nullptr, 16));
        const std::string skinId = brand::MarkSkinId(skin.skinId);
        p.skin.skinId = skinId;
        p.skin.fullSkinId = skinId;
        if (skin.hasSkin()) {
            p.skin.skinData.width = skin.skinWidth;
            p.skin.skinData.height = skin.skinHeight;
            p.skin.skinData.data = skin.skinRgba;
        }
        if (skin.hasCape()) {
            p.skin.capeData.width = skin.capeWidth;
            p.skin.capeData.height = skin.capeHeight;
            p.skin.capeData.data = skin.capeRgba;
            p.skin.capeId = skin.capeId;
            p.skin.capeOnClassic = true;
        }
        const char* geometry = skin.slimArms ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom";
        p.skin.skinResourcePack = std::string("{\"geometry\":{\"default\":\"") + geometry + "\"}}";
        p.skin.armSize = skin.slimArms ? proto::SkinArmSize::Slim : proto::SkinArmSize::Wide;
        p.skin.geometryData = B64UrlDecode(kDefaultSkinGeometryB64);
        p.skin.geometryDataVersion = "0.0.0";
        p.skin.animationData = std::string();
        p.skin.skinColor = static_cast<int32_t>(0xffb37b62u);
        p.skin.premium = false;
        p.skin.persona = false;
        p.skin.primaryUser = true;
        p.skin.trusted = "true";
        p.oldSkinName = lastSentSkinName;
        lastSentSkinName = skinId;
        p.skinName = skinId;
        return Send(p);
    }

    void GameSession::SetPose(float x, float y, float z, float yaw, float pitch) {
        if (!movement::ValidPlayerPosition(x, y, z) || !std::isfinite(yaw) || !std::isfinite(pitch))
            return;

        pose.x = x;
        pose.y = y;
        pose.z = z;
        pose.yaw = yaw;
        pose.pitch = pitch;
        pose.headYaw = yaw;
        pose.known = true;
    }

    void GameSession::RequestRespawn() {
        if(javaMode){java::Writer p;p.Var(0);SendJava(0x16,p);return;}
        proto::RespawnPacket r;
        r.position = {0, 0, 0};
        r.state = 2;
        r.runtimeEntityId = runtimeId;
        Log("bedrock", "respawn requested (client ready, runtime {})", runtimeId);
        Send(r);
    }

    bool GameSession::SendPlayerAction(uint32_t action, int bx, int by, int bz, int face) {
        if(javaMode)return SendJavaDig(action,bx,by,bz,face);
        proto::PlayerActionPacket p;
        p.runtimeEntityId = runtimeId;
        p.action = static_cast<proto::Action>(action);
        p.position = {bx, by, bz};
        p.resultPosition = p.position;
        p.face = face;
        Log("bedrock", "PlayerAction {} at ({},{},{})", action, bx, by, bz);
        return Send(p);
    }

    namespace {
        void LogHex(const char* what, const std::string& why, const std::vector<uint8_t>& body) {
            static std::atomic<int> budget{12};
            if (budget.fetch_sub(1, std::memory_order_relaxed) <= 0)
                return;
            std::cout << "[chunk] " << what << " parse failed: " << why << " (" << body.size()
                      << " bytes) head:";
            for (size_t i = 0; i < body.size() && i < 40; i++) {
                char b[4];
                snprintf(b, sizeof(b), " %02x", body[i]);
                std::cout << b;
            }
            std::cout << std::endl;
        }
    }

    void GameSession::PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey) {
        if (!account || loginKey.empty())
            return;
        std::lock_guard lock(gLoginMutex);
        CachedLogin& c = gLogins[loginKey];
        if (Fresh(c) ||
            (c.pending.valid() && c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return;
        c.pending = std::async(std::launch::async, [account, loginKey] {
                        auto identity = std::make_unique<ClientIdentity>();
                        if (!identity->Valid())
                            return false;

                        for (int attempt = 1; attempt <= 3; attempt++) {
                            xbox::Credentials creds;
                            std::string error;
                            if (account->LoginMinecraft(identity->PublicKeyB64(), "1.26.60", creds, error)) {
                                StoreLogin(loginKey, identity->Key(), creds);
                                Log("auth", "signed in ahead of the join");
                                return true;
                            }
                            Log("auth", "early sign-in attempt {} failed: {}", attempt, error);
                            std::this_thread::sleep_for(std::chrono::milliseconds(800 * attempt));
                        }
                        return false;
                    }).share();
    }

    void GameSession::NoteModChunk(bool loaded, int x, int z) const {
        auto& mm = mods::ModManager::Instance();
        const abi::Event event = loaded ? abi::Event::ChunkLoaded : abi::Event::ChunkUnloaded;
        if (!mm.Wants(event))
            return;
        abi::Writer w;
        w.write(abi::EventChunk{x, z, static_cast<abi::Dimension>(dimensionId.load())});
        mm.Queue(event, std::move(w));
    }

    void GameSession::HandleLevelChunk(const LevelChunkPacket& pkt,
                                           std::optional<ChunkLoadContext> resumed) {
        const uint64_t generation = ReceivedChunkGeneration(netLevel);
        const bool requestMode = IsRequestMode(pkt);
        const bool far = requestMode && std::max(std::abs(pkt.x - viewCenterChunk[0]),
                                                 std::abs(pkt.z - viewCenterChunk[1])) > nearRadius;
        ChunkLoadContext context;
        {
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration() || pkt.dimension != dimensionId)
                return;
            chunkLoadOrder.Synchronize(generation);
            if (resumed) {
                context = *resumed;
                if (!ChunkContextCurrent(context, false))
                    return;
            } else {
                NoteModChunk(true, pkt.x, pkt.z);
                if (netLevel.HasChunk(pkt.x, pkt.z)) {
                    netLevel.RemoveChunk(pkt.x, pkt.z);
                    blockEntities.RemoveChunk(pkt.x, pkt.z);
                }
                netLevel.EnsureChunk(pkt.x, pkt.z, true, far);
                context.order = chunkLoadOrder.BeginColumn(pkt.x, pkt.z);
                chunkChanges.erase({pkt.x, pkt.z});
                context.target = netLevel.CaptureChunkWriteTarget(pkt.x, pkt.z);
                {
                    std::lock_guard lock(reqMutex);
                    seenColumns.insert({pkt.x, pkt.z});
                }
                chunksReceived++;
                statLevelChunks++;
                lastColumnMs = static_cast<int64_t>(Level::NowMs());
            }
        }
        static int logged = 0;
        static int loggedFull = 0;
        const bool interesting = !pkt.payload.empty() || static_cast<int32_t>(pkt.subChunkCount) != 0;
        if (logged < 4 || (interesting && loggedFull < 40)) {
            logged++;
            if (interesting)
                loggedFull++;
            Log("chunk",
                "LevelChunk ({},{}) dim={} subChunkCount={} requestMode={} limit={} cache={} payload={}B",
                pkt.x, pkt.z, pkt.dimension, static_cast<int32_t>(pkt.subChunkCount), requestMode,
                pkt.highestSubchunkCount.value_or(-1), pkt.cacheEnabled, pkt.payload.size());
        }
        if (pkt.cacheEnabled) {
            HandleCachedColumn(pkt, context);
            return;
        }
        const DimensionInfo dim = ChunkCodec::Dimension(pkt.dimension);
        if (!requestMode) {
            const uint8_t* p = pkt.payload.data();
            size_t left = pkt.payload.size();
            std::vector<std::pair<int, SubChunkData>> parsed;
            size_t used = 0;
            const char* why = nullptr;
            if (!ChunkCodec::ParseColumn(p, left, pkt.subChunkCount, dim.MinSubChunk(), dim.slots, parsed,
                                         used, &why)) {
                LogHex("inline column", why ? why : "?", pkt.payload);
                std::lock_guard commitLock(chunkCommitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                {
                    std::lock_guard lock(reqMutex);
                    ColumnInfo& c = columns[ChunkPos{pkt.x, pkt.z}];
                    c.dim = pkt.dimension;
                    c.firstSubY = dim.MinSubChunk();
                    c.slots = dim.slots;
                }
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk(), dim.slots);
                return;
            }
            p += used;
            left -= used;
            {
                std::lock_guard commitLock(chunkCommitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                BlockPalette& blockPalette = BlockPalette::Instance();
                if (blockPalette.Sequential() && !parsed.empty()) {
                    const auto top = std::ranges::max_element(
                        parsed, [](const auto& a, const auto& b) { return a.first < b.first; });
                    if (!top->second.storages.empty() && !top->second.storages[0].persistent &&
                        top->second.storages[0].palette.size() == 1) {
                        const int32_t seen = top->second.storages[0].palette[0];
                        if (!blockPalette.SequenceVerified() && blockPalette.SequenceLoaded()) {
                            if (!blockPalette.CalibrateSequence(seen) && blockPalette.SequentialAir() != seen) {
                                blockPalette.SetSequentialAir(seen);
                                Log("block",
                                    "server uses sequential block ids but its air id {} does not match our "
                                    "table; treating it as air (table says '{}')",
                                    seen, blockPalette.Name(blockPalette.InternRuntime(seen)));
                            }
                        } else if (blockPalette.SequentialAir() < 0) {
                            blockPalette.SetSequentialAir(seen);
                        }
                    }
                }
            }
            struct Preparation {
                PreparedSubChunk chunk;
                bool valid = false;
            };
            std::vector<Preparation> prepared(parsed.size());
            const auto prepare = [this, &parsed, &prepared, &pkt](size_t i) {
                prepared[i].valid = PrepareSubChunk(pkt.x, pkt.z, parsed[i].first, parsed[i].second,
                                                    prepared[i].chunk);
            };
            if (parsed.size() >= 4 && decodePool)
                decodePool->ParallelFor(parsed.size(), prepare);
            else
                for (size_t i = 0; i < parsed.size(); ++i)
                    prepare(i);
            std::lock_guard commitLock(chunkCommitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            for (auto& result : prepared) {
                if (!result.valid || !chunkLoadOrder.MayWriteSection(context.order, result.chunk.absY))
                    continue;
                ApplyPendingChunkChanges(context, result.chunk);
                if (netLevel.SetPreparedSubChunk(pkt.x, pkt.z, result.chunk.absY,
                                                std::move(result.chunk.storage), context.target)) {
                    chunkLoadOrder.RecordSectionWrite(context.order, result.chunk.absY);
                    statSubChunksApplied++;
                }
            }
            if (left > 0)
                ParseBlockEntities(p, left, true, &context);
            netLevel.MarkComplete(pkt.x, pkt.z);
        } else {
            std::lock_guard commitLock(chunkCommitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            ApplyBiomeColumn(pkt.x, pkt.z, pkt.payload);
            const int slots = RequestSlots(pkt, dim.slots);
            {
                std::lock_guard lock(reqMutex);
                ColumnInfo& c = columns[ChunkPos{pkt.x, pkt.z}];
                c.dim = pkt.dimension;
                c.firstSubY = dim.MinSubChunk();
                c.slots = slots;
                c.biomes = pkt.payload;
            }
            if (far) {
                constexpr int kFarSlots = 3;
                const int take = std::min(slots, kFarSlots);
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk() + slots - take, take,
                                      true);
            } else {
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk(), slots);
            }
        }
    }

    void GameSession::ParseBlockEntities(const uint8_t* data, size_t size, bool scan,
                                            const ChunkLoadContext* context) {
        size_t at = 0;
        while (at + 3 <= size) {
            if (scan && !(data[at] == 0x0A && data[at + 1] == 0x00)) {
                at++;
                continue;
            }
            json::Value nbt;
            const size_t used = NetworkNbtPrefix(data + at, size - at, nbt);
            if (!used) {
                if (!scan)
                    return;
                at++;
                continue;
            }
            const json::Value* x = nbt.Find("x");
            const json::Value* y = nbt.Find("y");
            const json::Value* z = nbt.Find("z");
            if (x && y && z && x->IsNumber() && y->IsNumber() && z->IsNumber()) {
                const int bx = static_cast<int>(x->number), by = static_cast<int>(y->number),
                          bz = static_cast<int>(z->number);
                if (!context || ((bx >> 4) == context->order.x && (bz >> 4) == context->order.z &&
                                 chunkLoadOrder.MayWriteSection(context->order, by >> 4) &&
                                 !HasNewerChunkBlockEntity(*context, bx, by, bz)))
                    blockEntities.Set(bx, by, bz, nbt);
            }
            at += used;
        }
    }

    void GameSession::ApplyBiomeColumn(int cx, int cz, const std::vector<uint8_t>& payload) {
        const DimensionInfo& dim = ChunkCodec::Dimension(dimensionId);
        size_t off = 0;
        int parsed = 0;
        for (int i = 0; i < dim.slots; i++) {
            if (off >= payload.size())
                break;
            if (payload[off] == 0xFF) {
                off += 1;
                continue;
            }
            uint8_t hdr = payload[off++];
            if (!(hdr & 1)) {
                break;
            }
            unsigned bpb = hdr >> 1;
            if (bpb != 0 && bpb != 1 && bpb != 2 && bpb != 3 && bpb != 4 && bpb != 5 && bpb != 6 &&
                bpb != 8 && bpb != 16) {
                break;
            }
            size_t nwords = 0;
            if (bpb != 0) {
                unsigned perWord = 32 / bpb;
                nwords = (4096 + perWord - 1) / perWord;
                if (off + nwords * 4 > payload.size())
                    break;
            }
            PaletteStorage storage;
            storage.bitsPerBlock = static_cast<int>(bpb);
            storage.words.resize(nwords);
            for (size_t word = 0; word < nwords; ++word) {
                const uint8_t* bytes = payload.data() + off + word * 4;
                storage.words[word] = static_cast<uint32_t>(bytes[0]) |
                                      (static_cast<uint32_t>(bytes[1]) << 8) |
                                      (static_cast<uint32_t>(bytes[2]) << 16) |
                                      (static_cast<uint32_t>(bytes[3]) << 24);
            }
            off += nwords * 4;
            auto& pal = storage.palette;
            if (bpb == 0) {
                wire::Reader pr(payload.data() + off, payload.size() - off);
                int32_t v = 0;
                if (!pr.ReadZigzag32(v))
                    break;
                off = static_cast<size_t>(pr.Cursor() - payload.data());
                pal.push_back(v);
            } else {
                wire::Reader pr(payload.data() + off, payload.size() - off);
                int32_t cnt = 0;
                if (!pr.ReadZigzag32(cnt) || cnt <= 0 || cnt > 4096)
                    break;
                pal.resize(static_cast<size_t>(cnt));
                bool ok = true;
                for (int32_t k = 0; k < cnt; k++) {
                    if (!pr.ReadZigzag32(pal[static_cast<size_t>(k)])) {
                        ok = false;
                        break;
                    }
                }
                if (!ok)
                    break;
                off = static_cast<size_t>(pr.Cursor() - payload.data());
            }
            ChunkCodec::CellIndices idx;
            if (!ChunkCodec::ExpandIndices(storage, idx))
                continue;
            std::array<uint8_t, ChunkCodec::kCells> cells;
            for (int c = 0; c < ChunkCodec::kCells; c++) {
                int32_t b = pal[idx[static_cast<size_t>(c)]];
                if (b < 0)
                    b = 0;
                if (b > 255)
                    b = 1;
                cells[static_cast<size_t>(c)] = static_cast<uint8_t>(b);
            }
            netLevel.SetBiomeSubChunk(cx, cz, dim.MinSubChunk() + i, cells.data());
            parsed++;
        }
        static int logged = 0;
        if (logged < 3) {
            logged++;
            Log("chunk", "biome column ({},{}) subchunks={} payload={}B", cx, cz, parsed, payload.size());
        }
    }

    void GameSession::HandleSubChunk(const SubchunkPacket& pkt) {
        const uint64_t generation = ReceivedChunkGeneration(netLevel);
        {
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration() || pkt.dimension != dimensionId)
                return;
            chunkLoadOrder.Synchronize(generation);
        }
        statSubChunkReplies++;
        std::vector<SubChunkBody> bodies;
        bodies.reserve(pkt.entries.size());
        std::vector<uint64_t> missing, have;
        for (const SubChunkEntryEntry& e : pkt.entries) {
            const int cx = pkt.origin.x + e.dx, absY = pkt.origin.y + e.dy, cz = pkt.origin.z + e.dz;
            SubChunkBody body;
            body.key = std::make_tuple(pkt.dimension, cx, absY, cz);
            {
                std::lock_guard commitLock(chunkCommitMutex);
                if (generation != netLevel.IngestGeneration())
                    return;
                body.context.target = netLevel.CaptureChunkWriteTarget(cx, cz);
                if (!body.context.target.incarnation && !pkt.cacheEnabled)
                    continue;
                body.context.order = chunkLoadOrder.BeginSlot(cx, absY, cz);
            }
            // Only packet-owned payloads are borrowed. A missing payload uses
            // this job's empty owned vector and never refers to a loop temporary.
            body.borrowed = e.payload ? &*e.payload : nullptr;
            const unsigned resultId = static_cast<unsigned>(e.result);
            statResult[resultId < 7 ? resultId : 7]++;
            {
                static int shown = 0;
                if (shown++ < 12)
                    Log("chunk", "reply ({},{},{}) result={} payload={}B blob={}", cx, absY, cz, resultId,
                        body.Bytes().size(), e.blobId.value_or(0));
            }
            if (e.result == SubChunkEntryEntryResult::SuccessAllAir) {
                body.allAir = true;
                bodies.push_back(std::move(body));
                continue;
            }
            if (e.result != SubChunkEntryEntryResult::Success) {
                body.hasData = false;
                body.retry = e.result != SubChunkEntryEntryResult::YIndexOutOfBounds &&
                             e.result != SubChunkEntryEntryResult::InvalidDimension;
                bodies.push_back(std::move(body));
                continue;
            }
            if (!pkt.cacheEnabled || !e.blobId) {
                bodies.push_back(std::move(body));
                continue;
            }
            BlobWait wait;
            wait.hashes = {*e.blobId};
            wait.slot = body.key;
            wait.context = body.context;
            wait.tail = body.Bytes();
            if (LoadBlobs(wait, missing, have)) {
                body.owned = JoinBlobs(wait);
                body.borrowed = nullptr;
                bodies.push_back(std::move(body));
            }
        }
        SendBlobStatus(missing, have);
        DecodeSubChunkBodies(bodies);
    }

    void GameSession::DecodeSubChunkBodies(const std::vector<SubChunkBody>& bodies) {
        struct Preparation {
            PreparedSubChunk chunk;
            size_t consumed = 0;
            bool valid = false;
        };
        std::vector<Preparation> prepared(bodies.size());
        const auto decode = [this, &bodies, &prepared](size_t i) {
            const auto& body = bodies[i];
            auto& result = prepared[i];
            const int cx = std::get<1>(body.key), absY = std::get<2>(body.key), cz = std::get<3>(body.key);
            result.chunk.absY = absY;
            if (!body.hasData)
                return;
            if (body.allAir) {
                result.valid = true;
                return;
            }
            const auto& bytes = body.Bytes();
            SubChunkData sc;
            const char* why = nullptr;
            if (!ChunkCodec::ParseSubChunk(bytes.data(), bytes.size(), sc, result.consumed, &why)) {
                LogHex("SubChunk payload", why ? why : "?", bytes);
                return;
            }
            result.valid = PrepareSubChunk(cx, cz, absY, sc, result.chunk);
        };
        if (bodies.size() >= 4 && decodePool)
            decodePool->ParallelFor(bodies.size(), decode);
        else
            for (size_t i = 0; i < bodies.size(); ++i)
                decode(i);

        // Preparation can finish in any order. Publication follows the original
        // entry order, including all-air and failure entries, under one reset guard.
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        for (size_t i = 0; i < bodies.size(); ++i) {
            const auto& body = bodies[i];
            auto& result = prepared[i];
            if (!ChunkContextCurrent(body.context, body.requireLatest))
                continue;
            if (!body.hasData) {
                CompleteRequest(body.key, body.retry);
                continue;
            }
            if (!result.valid) {
                CompleteRequest(body.key, true);
                continue;
            }
            if (body.requireLatest && !chunkLoadOrder.MayWriteSection(body.context.order, result.chunk.absY)) {
                CompleteRequest(body.key, false);
                continue;
            }
            ApplyPendingChunkChanges(body.context, result.chunk);
            const bool installed = netLevel.SetPreparedSubChunk(std::get<1>(body.key), std::get<3>(body.key),
                                                               result.chunk.absY, std::move(result.chunk.storage),
                                                               body.context.target);
            if (!installed)
                continue;
            chunkLoadOrder.RecordSectionWrite(body.context.order, result.chunk.absY);
            if (!body.allAir)
                statSubChunksApplied++;
            CompleteRequest(body.key, false);
            const auto& bytes = body.Bytes();
            if (!body.allAir && result.consumed < bytes.size())
                ParseBlockEntities(bytes.data() + result.consumed, bytes.size() - result.consumed, false,
                                     body.requireLatest ? &body.context : nullptr);
        }
    }

    bool GameSession::LoadBlobs(BlobWait& wait, std::vector<uint64_t>& missing, std::vector<uint64_t>& have) {
        wait.parts.assign(wait.hashes.size(), {});
        wait.filled.assign(wait.hashes.size(), false);
        wait.missing = 0;
        for (size_t i = 0; i < wait.hashes.size(); i++) {
            if (BlobCache::Instance().Get(wait.hashes[i], wait.parts[i])) {
                wait.filled[i] = true;
                have.push_back(wait.hashes[i]);
            } else {
                wait.missing++;
            }
        }
        statBlobHit += wait.hashes.size() - wait.missing;
        statBlobMiss += wait.missing;
        if (wait.missing == 0)
            return true;
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        if (!ChunkContextCurrent(wait.context, !wait.column.has_value()))
            return false;
        auto& weakChanges = chunkChanges[{wait.context.order.x, wait.context.order.z}];
        wait.context.changes = weakChanges.lock();
        if (!wait.context.changes ||
            wait.context.changes->target.generation != wait.context.target.generation ||
            wait.context.changes->target.incarnation != wait.context.target.incarnation) {
            wait.context.changes = std::make_shared<DeferredChunkChanges>();
            wait.context.changes->target = wait.context.target;
            weakChanges = wait.context.changes;
        }
        std::lock_guard<std::mutex> lk(blobMutex);
        const uint64_t id = nextBlobWait++;
        for (size_t i = 0; i < wait.hashes.size(); i++) {
            if (wait.filled[i])
                continue;
            auto& waiters = blobWaiters[wait.hashes[i]];
            if (waiters.empty())
                missing.push_back(wait.hashes[i]);
            waiters.push_back(id);
        }
        wait.askedAt = std::chrono::steady_clock::now();
        blobWaits.emplace(id, std::move(wait));
        return false;
    }

    std::vector<uint8_t> GameSession::JoinBlobs(BlobWait& wait) {
        size_t total = wait.tail.size();
        for (const auto& part : wait.parts)
            total += part.size();
        std::vector<uint8_t> out;
        out.reserve(total);
        for (const auto& part : wait.parts)
            out.insert(out.end(), part.begin(), part.end());
        out.insert(out.end(), wait.tail.begin(), wait.tail.end());
        return out;
    }

    void GameSession::SendBlobStatus(const std::vector<uint64_t>& missing, const std::vector<uint64_t>& have) {
        constexpr size_t kMaxPerList = 0xFFF;
        size_t m = 0, h = 0;
        while (m < missing.size() || h < have.size()) {
            ClientCacheBlobStatusPacket status;
            const size_t mn = std::min(kMaxPerList, missing.size() - m), hn = std::min(kMaxPerList, have.size() - h);
            status.missing.assign(missing.begin() + static_cast<std::ptrdiff_t>(m),
                                  missing.begin() + static_cast<std::ptrdiff_t>(m + mn));
            status.have.assign(have.begin() + static_cast<std::ptrdiff_t>(h),
                               have.begin() + static_cast<std::ptrdiff_t>(h + hn));
            m += mn;
            h += hn;
            Send(status);
        }
    }

    void GameSession::HandleCachedColumn(const LevelChunkPacket& pkt, const ChunkLoadContext& context) {
        BlobWait wait;
        wait.hashes = pkt.blobs;
        wait.tail = pkt.payload;
        wait.context = context;
        wait.column = pkt;
        wait.column->cacheEnabled = false;
        wait.column->blobs.clear();
        wait.column->payload.clear();
        std::vector<uint64_t> missing, have;
        const bool ready = LoadBlobs(wait, missing, have);
        SendBlobStatus(missing, have);
        if (!ready)
            return;
        LevelChunkPacket full = std::move(*wait.column);
        full.payload = JoinBlobs(wait);
        HandleLevelChunk(full, context);
    }

    void GameSession::HandleCacheMiss(const ClientCacheMissResponsePacket& pkt) {
        const uint64_t generation = ReceivedChunkGeneration(netLevel);
        if (generation != netLevel.IngestGeneration())
            return;
        std::vector<BlobWait> ready;
        for (const Blob& blob : pkt.blobs)
            BlobCache::Instance().Put(blob.hash, blob.payload.data(), blob.payload.size());
        BlobCache::Instance().Flush();
        {
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            chunkLoadOrder.Synchronize(generation);
            std::lock_guard lock(blobMutex);
            for (const Blob& blob : pkt.blobs) {
                const auto waiters = blobWaiters.find(blob.hash);
                if (waiters == blobWaiters.end())
                    continue;
                for (const uint64_t id : waiters->second) {
                    const auto it = blobWaits.find(id);
                    if (it == blobWaits.end())
                        continue;
                    BlobWait& wait = it->second;
                    for (size_t i = 0; i < wait.hashes.size(); i++) {
                        if (wait.filled[i] || wait.hashes[i] != blob.hash)
                            continue;
                        wait.parts[i] = blob.payload;
                        wait.filled[i] = true;
                        wait.missing--;
                    }
                    if (wait.missing == 0) {
                        if (ChunkContextCurrent(wait.context, !wait.column.has_value()))
                            ready.push_back(std::move(wait));
                        blobWaits.erase(it);
                    }
                }
                blobWaiters.erase(waiters);
            }
        }
        std::vector<SubChunkBody> bodies;
        for (BlobWait& wait : ready) {
            if (!wait.column) {
                SubChunkBody body;
                body.key = wait.slot;
                body.context = wait.context;
                body.owned = JoinBlobs(wait);
                body.requireLatest = true;
                bodies.push_back(std::move(body));
                continue;
            }
            LevelChunkPacket full = std::move(*wait.column);
            full.payload = JoinBlobs(wait);
            HandleLevelChunk(full, wait.context);
        }
        DecodeSubChunkBodies(bodies);
    }

    void GameSession::RetryBlobWaits() {
        constexpr auto kAskAgain = std::chrono::seconds(3);
        constexpr int kMaxAsks = 3;
        const auto now = std::chrono::steady_clock::now();
        std::vector<uint64_t> missing;
        {
            std::lock_guard commitLock(chunkCommitMutex);
            chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
            std::vector<std::tuple<int, int, int, int>> dropped;
            std::vector<std::pair<ChunkLoadContext, int>> droppedColumns;
            {
                std::lock_guard lock(blobMutex);
                for (auto it = blobWaits.begin(); it != blobWaits.end();) {
                    BlobWait& wait = it->second;
                    const bool current = ChunkContextCurrent(wait.context, !wait.column.has_value());
                    if (current && now - wait.askedAt < kAskAgain) {
                        ++it;
                        continue;
                    }
                    if (current && ++wait.asks < kMaxAsks) {
                        wait.askedAt = now;
                        for (size_t i = 0; i < wait.hashes.size(); i++)
                            if (!wait.filled[i])
                                missing.push_back(wait.hashes[i]);
                        ++it;
                        continue;
                    }
                    for (size_t i = 0; i < wait.hashes.size(); i++) {
                        const auto waiters = blobWaiters.find(wait.hashes[i]);
                        if (waiters == blobWaiters.end())
                            continue;
                        std::erase(waiters->second, it->first);
                        if (waiters->second.empty())
                            blobWaiters.erase(waiters);
                    }
                    if (current) {
                        if (wait.column)
                            droppedColumns.emplace_back(wait.context, wait.column->dimension);
                        else
                            dropped.push_back(wait.slot);
                    }
                    it = blobWaits.erase(it);
                }
            }
            std::erase_if(chunkChanges, [](const auto& entry) { return entry.second.expired(); });
            for (const auto& key : dropped)
                CompleteRequest(key, true);
            // A lost full-column cache response must not leave its reserved column
            // empty forever. Request only sections that no newer reply has filled.
            for (const auto& [context, dimension] : droppedColumns) {
                const DimensionInfo info = ChunkCodec::Dimension(dimension);
                {
                    std::lock_guard lock(reqMutex);
                    ColumnInfo& column = columns[{context.order.x, context.order.z}];
                    column.dim = dimension;
                    column.firstSubY = info.MinSubChunk();
                    column.slots = info.slots;
                }
                for (int i = 0; i < info.slots; ++i) {
                    const int y = info.MinSubChunk() + i;
                    if (!netLevel.HasSectionAt(context.order.x * 16, y * 16, context.order.z * 16))
                        QueueSubChunkRequests(dimension, context.order.x, context.order.z, y, 1);
                }
            }
        }
        std::sort(missing.begin(), missing.end());
        missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
        SendBlobStatus(missing, {});
    }

    bool GameSession::PrepareSubChunk(int cx, int cz, int absSubY, const SubChunkData& sc,
                                         PreparedSubChunk& prepared) {
        prepared.absY = absSubY;
        if (sc.storages.empty()) {
            prepared.storage = Chunk::PreparedSection{};
            return true;
        }
        if (sc.hasYIndex && sc.yIndex != absSubY) {
            static std::atomic<int> mismatches{0};
            if (mismatches++ < 16)
                Log("chunk", "sub-chunk ({},{}) y mismatch: placed at {} but payload says {}", cx, cz,
                    absSubY, static_cast<int>(sc.yIndex));
            absSubY = sc.yIndex;
            prepared.absY = absSubY;
        }
        const PaletteStorage& st = sc.storages[0];
        ChunkCodec::CellIndices idx;
        if (!ChunkCodec::ExpandIndices(st, idx)) {
            static std::atomic<int> logged{0};
            if (logged++ < 8)
                Log("chunk", "sub-chunk ({},{},{}) storage did not expand (bpb={} palette={})", cx, absSubY,
                    cz, st.bitsPerBlock, st.palette.size());
            return false;
        }
        std::vector<uint16_t> local(st.palette.size());
        for (size_t i = 0; i < local.size(); i++) {
            local[i] = st.persistent ? BlockPalette::Instance().Intern(st.palette[i])
                       : (st.palette[i] == 0 && !BlockPalette::Instance().Sequential())
                           ? uint16_t(0)
                           : BlockPalette::Instance().InternRuntime(st.palette[i]);
            static std::atomic<int> unknownLogged{0};
            if (local[i] != 0 && unknownLogged < 20 && BlockPalette::Instance().NamesLoaded() &&
                BlockPalette::Instance().Name(local[i]).empty()) {
                unknownLogged++;
                Log("chunk", "unknown block state hash {} in sub-chunk ({},{},{})", st.palette[i], cx,
                    absSubY, cz);
            }
        }
        std::array<uint16_t, ChunkCodec::kCells> cells;
        for (int i = 0; i < ChunkCodec::kCells; i++)
            cells[static_cast<size_t>(i)] = local[idx[static_cast<size_t>(i)]];
        std::array<uint16_t, ChunkCodec::kCells> liquid{};
        const uint16_t* liquidPtr = nullptr;
        if (sc.storages.size() > 1) {
            const PaletteStorage& ls = sc.storages[1];
            ChunkCodec::CellIndices lidx;
            if (ChunkCodec::ExpandIndices(ls, lidx)) {
                std::vector<uint16_t> llocal(ls.palette.size());
                for (size_t i = 0; i < llocal.size(); i++)
                    llocal[i] = ls.persistent ? BlockPalette::Instance().Intern(ls.palette[i])
                                              : BlockPalette::Instance().InternRuntime(ls.palette[i]);
                bool any = false;
                for (int i = 0; i < ChunkCodec::kCells; i++) {
                    liquid[static_cast<size_t>(i)] = llocal[lidx[static_cast<size_t>(i)]];
                    any = any || liquid[static_cast<size_t>(i)] != 0;
                }
                if (any)
                    liquidPtr = liquid.data();
            }
        }
        prepared.storage = Chunk::PrepareSection(cells.data(), liquidPtr);
        {
            static std::atomic<int> shown{0};
            if (shown++ < 12)
                Log("chunk", "decoded ({},{},{}) bpb={} palette={} layers={}", cx, absSubY, cz,
                    st.bitsPerBlock, st.palette.size(), sc.storages.size());
        }
        return true;
    }

    bool GameSession::ChunkContextCurrent(const ChunkLoadContext& context, bool requireSlot) const {
        const auto current = netLevel.CaptureChunkWriteTarget(context.order.x, context.order.z);
        if (!context.target.incarnation || current.generation != context.target.generation ||
            current.generation != context.order.generation || current.incarnation != context.target.incarnation)
            return false;
        return requireSlot ? chunkLoadOrder.CurrentSlot(context.order)
                           : chunkLoadOrder.CurrentColumn(context.order);
    }

    bool GameSession::ChunkInputCurrent() const {
        return ReceivedChunkGeneration(netLevel) == netLevel.IngestGeneration();
    }

    std::shared_ptr<GameSession::DeferredChunkChanges> GameSession::ActiveChunkChanges(int x, int y, int z) {
        if (y < Chunk::MIN_Y || y >= Chunk::MIN_Y + Chunk::HEIGHT)
            return {};
        const auto found = chunkChanges.find({x >> 4, z >> 4});
        if (found == chunkChanges.end())
            return {};
        auto changes = found->second.lock();
        const auto target = netLevel.CaptureChunkWriteTarget(x >> 4, z >> 4);
        if (!changes || changes->target.generation != target.generation ||
            changes->target.incarnation != target.incarnation || !target.incarnation) {
            chunkChanges.erase(found);
            return {};
        }
        return changes;
    }

    void GameSession::RecordChunkCellUpdate(int x, int y, int z, unsigned layer, uint16_t value) {
        if (layer > 1)
            return;
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const unsigned cell = static_cast<unsigned>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            const uint16_t key = static_cast<uint16_t>(cell * 2 + layer);
            changes->sections[y >> 4].cells[key] = {chunkLoadOrder.NextEditRevision(), value};
        }
    }

    void GameSession::RecordChunkBlockEntityUpdate(int x, int y, int z) {
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const uint16_t cell = static_cast<uint16_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            changes->sections[y >> 4].blockEntities[cell] = chunkLoadOrder.NextEditRevision();
        }
    }

    void GameSession::ApplyPendingChunkChanges(const ChunkLoadContext& context, PreparedSubChunk& prepared) const {
        if (!context.changes)
            return;
        const auto section = context.changes->sections.find(prepared.absY);
        if (section == context.changes->sections.end())
            return;
        for (const auto& [key, edit] : section->second.cells) {
            if (edit.revision <= context.order.revision)
                continue;
            const int cell = key >> 1;
            if ((key & 1) == 0)
                prepared.storage.SetBlock(cell, edit.value);
            else
                prepared.storage.SetLiquid(cell, edit.value);
        }
    }

    bool GameSession::HasNewerChunkBlockEntity(const ChunkLoadContext& context, int x, int y, int z) const {
        if (!context.changes)
            return false;
        const auto section = context.changes->sections.find(y >> 4);
        if (section == context.changes->sections.end())
            return false;
        const uint16_t cell = static_cast<uint16_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
        const auto change = section->second.blockEntities.find(cell);
        return change != section->second.blockEntities.end() && change->second > context.order.revision;
    }

    void GameSession::QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count, bool far) {
        bool idle = false;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (int i = 0; i < count; i++) {
                auto key = std::make_tuple(dim, cx, firstSubY + i, cz);
                if (!requestedSlots.insert(key).second)
                    continue;
                colPending[{cx, cz}]++;
                retries.erase(key);
                (far ? reqQueueFar : reqQueue).push(key);
            }
            idle = colPending.find({cx, cz}) == colPending.end();
        }
        if (idle)
            netLevel.MarkComplete(cx, cz);
    }

    void GameSession::ReloadChunks() {
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        std::vector<std::pair<ChunkPos, ColumnInfo>> cols;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (const auto& [pos, info] : columns)
                cols.emplace_back(pos, ColumnInfo{info.dim, info.firstSubY, info.slots, {}});
            requestedSlots.clear();
            colPending.clear();
            retries.clear();
            inflight.clear();
            reqQueue = {};
            reqQueueFar = {};
        }
        for (const auto& [pos, info] : cols) {
            if (info.dim != dimensionId)
                continue;
            const bool far = std::max(std::abs(pos.x - viewCenterChunk[0]),
                                      std::abs(pos.z - viewCenterChunk[1])) > nearRadius;
            if (far) {
                const int take = std::min(info.slots, 3);
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY + info.slots - take, take, true);
            } else {
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots);
            }
        }
        netLevel.MarkAllDirty();
        Log("chunk", "reload requested for {} columns", cols.size());
    }

    void GameSession::DropSlot(const std::tuple<int, int, int, int>& key,
                                  std::vector<std::pair<int, int>>& completed) {
        if (requestedSlots.erase(key) == 0)
            return;
        const std::pair<int, int> column{std::get<1>(key), std::get<3>(key)};
        const auto it = colPending.find(column);
        if (it != colPending.end() && --it->second <= 0) {
            colPending.erase(it);
            completed.push_back(column);
        }
    }

    void GameSession::FinishColumns(const std::vector<std::pair<int, int>>& columns) {
        for (const auto& column : columns)
            netLevel.MarkComplete(column.first, column.second);
    }

    bool GameSession::ColumnSettled(int cx, int cz) const {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(reqMutex));
        if (javaMode) return netLevel.ColumnReady(cx,cz);
        if (!seenColumns.contains({cx, cz}))
            return false;
        return colPending.find({cx, cz}) == colPending.end();
    }

    void GameSession::NoteTime(int64_t v) {
        std::lock_guard<std::mutex> lk(timeMutex);
        timeTotal = v >= 0 ? v : ((v % 24000) + 24000) % 24000;
        timeAt = SimClock::Now();
    }

    void GameSession::NoteClock(int64_t time, bool paused) {
        std::lock_guard<std::mutex> lk(timeMutex);
        timeTotal = time;
        clockPaused = paused;
        timeAt = SimClock::Now();
    }

    void GameSession::SetDayCycle(bool running) {
        std::lock_guard<std::mutex> lk(timeMutex);
        const auto now = SimClock::Now();
        if (timeTotal >= 0 && dayCycleRunning && !clockPaused && timeAt.time_since_epoch().count() != 0)
            timeTotal += std::chrono::duration_cast<std::chrono::milliseconds>(now - timeAt).count() / 50;
        timeAt = now;
        dayCycleRunning = running;
    }

    bool GameSession::GetWorldTicks(double& outTicks) const {
        std::lock_guard<std::mutex> lk(timeMutex);
        if (timeTotal < 0)
            return false;
        double advance = 0.0;
        if (dayCycleRunning && !clockPaused && timeAt.time_since_epoch().count() != 0)
            advance = std::chrono::duration<double, std::milli>(SimClock::Now() - timeAt).count() / 50.0;
        outTicks = static_cast<double>(timeTotal) + advance;
        return true;
    }

    bool GameSession::GetWorldTime(int64_t& outDay, int& outTicksOfDay) const {
        std::lock_guard<std::mutex> lk(timeMutex);
        if (timeTotal < 0)
            return false;
        int64_t adv =
            dayCycleRunning && !clockPaused
                ? std::chrono::duration_cast<std::chrono::milliseconds>(SimClock::Now() - timeAt).count() / 50
                : 0;
        int64_t total = timeTotal + adv;
        outDay = total / 24000;
        outTicksOfDay = static_cast<int>(total % 24000);
        return true;
    }

    void GameSession::CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry) {
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            inflight.erase(key);
            if (retry && requestedSlots.contains(key) && ++retries[key] <= kMaxSubChunkRetries) {
                reqQueue.push(key);
                return;
            }
            retries.erase(key);
            DropSlot(key, completed);
        }
        FinishColumns(completed);
    }

    int GameSession::PendingSubChunkRequests() const {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(reqMutex));
        return static_cast<int>(reqQueue.size());
    }

    void GameSession::FillUnstreamedColumns() {
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        const auto now = std::chrono::steady_clock::now();
        if (now - lastFill < std::chrono::milliseconds(750))
            return;
        if (static_cast<int64_t>(Level::NowMs()) - lastColumnMs.load() < 1500 || lastColumnMs.load() == 0)
            return;
        lastFill = now;
        const int cx = viewCenterChunk[0], cz = viewCenterChunk[1];
        int radius = chunkRadius;
        if (const int granted = grantedRadius.load(); granted > 0)
            radius = std::min(radius, granted);
        if (viewRadiusChunks > 0)
            radius = std::min(radius, viewRadiusChunks);
        const DimensionInfo& dim = ChunkCodec::Dimension(dimensionId);
        constexpr size_t kPerScan = 48;
        std::vector<ChunkPos> missing;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (int ring = 0; ring <= radius && missing.size() < kPerScan; ring++) {
                for (int dx = -ring; dx <= ring && missing.size() < kPerScan; dx++) {
                    for (int dz = -ring; dz <= ring && missing.size() < kPerScan; dz++) {
                        if (std::max(std::abs(dx), std::abs(dz)) != ring ||
                            dx * dx + dz * dz > radius * radius)
                            continue;
                        if (!seenColumns.contains({cx + dx, cz + dz}))
                            missing.push_back({cx + dx, cz + dz});
                    }
                }
            }
        }
        if (missing.empty())
            return;
        for (const ChunkPos& p : missing) {
            const bool far = std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius;
            netLevel.EnsureChunk(p.x, p.z, true, far);
            {
                std::lock_guard<std::mutex> lk(reqMutex);
                seenColumns.insert({p.x, p.z});
                ColumnInfo& c = columns[p];
                c.dim = dimensionId;
                c.firstSubY = dim.MinSubChunk();
                c.slots = dim.slots;
            }
            if (far) {
                QueueSubChunkRequests(dimensionId, p.x, p.z, dim.MinSubChunk() + 6, 8, true);
            } else {
                QueueSubChunkRequests(dimensionId, p.x, p.z, dim.MinSubChunk(), dim.slots, false);
            }
        }
        statFilled += missing.size();
        static int logged = 0;
        if (logged++ < 8)
            Log("chunk",
                "client-side generation: requesting {} columns the server did not stream ({} so far, radius "
                "{})",
                missing.size(), statFilled, radius);
    }

    void GameSession::UpdateColumnLod() {
        const int cx = viewCenterChunk[0], cz = viewCenterChunk[1];
        if (cx == lodScanCentre[0] && cz == lodScanCentre[1] && nearRadius == lodScanRadius)
            return;
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        lodScanRadius = nearRadius;
        lodScanCentre[0] = cx;
        lodScanCentre[1] = cz;
        std::vector<ChunkPos> candidates, demote;
        std::unordered_set<ChunkPos, ChunkPosHash> recoverable;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            // Inline (server-supplied) columns are not recoverable LOD work.
            // When there are none, the full level walk below cannot demote
            // anything and there are no promotion candidates.
            if (columns.empty()) return;
            recoverable.reserve(columns.size());
            for (const auto& entry : columns) {
                recoverable.insert(entry.first);
                if (std::max(std::abs(entry.first.x - cx), std::abs(entry.first.z - cz)) <= nearRadius)
                    candidates.push_back(entry.first);
            }
        }
        {
            std::lock_guard<std::mutex> lk(netLevel.mutex);
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                            [&](const ChunkPos& p) {
                                                const auto found = netLevel.chunks.find(p);
                                                return found != netLevel.chunks.end() &&
                                                       !found->second.lodOnly;
                                            }),
                             candidates.end());
            for (const auto& entry : netLevel.chunks) {
                const ChunkPos& p = entry.first;
                if (!entry.second.lodOnly && recoverable.contains(p) &&
                    std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius + 3)
                    demote.push_back(p);
            }
        }
        std::vector<std::pair<ChunkPos, ColumnInfo>> promote;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (const ChunkPos& p : candidates)
                if (const auto found = columns.find(p); found != columns.end())
                    promote.emplace_back(p, found->second);
        }
        for (const ChunkPos& p : demote) {
            netLevel.RemoveChunk(p.x, p.z);
            blockEntities.RemoveChunk(p.x, p.z);
            NoteModChunk(false, p.x, p.z);
        }
        if (!demote.empty()) {
            std::lock_guard<std::mutex> lk(reqMutex);
            const std::unordered_set<ChunkPos, ChunkPosHash> discarded(demote.begin(), demote.end());
            ForgetColumnRequestsIf([&](const ChunkPos& p) { return discarded.contains(p); });
        }
        for (const auto& [pos, info] : promote) {
            if (info.slots <= 0)
                continue;
            if (!netLevel.PromoteLodOnly(pos.x, pos.z)) {
                netLevel.EnsureChunk(pos.x, pos.z, true, false);
                std::lock_guard<std::mutex> lk(reqMutex);
                seenColumns.insert({pos.x, pos.z});
            }
            ApplyBiomeColumn(pos.x, pos.z, info.biomes);
            QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots, false);
        }
    }

    void GameSession::PumpRequests(int budget) {
        constexpr size_t kMaxBatch = 32;
        RetryBlobWaits();
        auto now = std::chrono::steady_clock::now();
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (auto it = inflight.begin(); it != inflight.end();) {
                if (now - it->second < std::chrono::seconds(5)) {
                    ++it;
                    continue;
                }
                auto key = it->first;
                it = inflight.erase(it);
                if (requestedSlots.contains(key) && ++retries[key] <= kMaxSubChunkRetries) {
                    reqQueue.push(key);
                } else {
                    retries.erase(key);
                    DropSlot(key, completed);
                }
            }
        }
        FinishColumns(completed);
        const auto deadline = now + std::chrono::milliseconds(Initialized() ? 2 : 6);
        for (int i = 0; i < budget && (i == 0 || std::chrono::steady_clock::now() < deadline); i++) {
            int dimension = 0, cx = 0, cz = 0, firstY = 0, count = 0;
            {
                std::lock_guard<std::mutex> lk(reqMutex);
                const bool farOk = netLevel.lodOnlyCount.load() < 1500 && inflight.size() < 3000;
                reqQueue.SetCenter(viewCenterChunk[0], viewCenterChunk[1]);
                reqQueueFar.SetCenter(viewCenterChunk[0], viewCenterChunk[1]);
                const auto discardStale = [&](NearestQueue& q) {
                    while (!q.empty() && !requestedSlots.contains(q.front())) q.pop();
                };
                discardStale(reqQueue);
                discardStale(reqQueueFar);
                NearestQueue& queue = !reqQueue.empty() ? reqQueue : reqQueueFar;
                if (queue.empty() || (&queue == &reqQueueFar && !farOk))
                    break;
                auto key = queue.front();
                dimension = std::get<0>(key);
                cx = std::get<1>(key);
                firstY = std::get<2>(key);
                cz = std::get<3>(key);
                std::array<int, kMaxBatch> ys{};
                size_t used = 0;
                while (!queue.empty() && used < kMaxBatch) {
                    auto k = queue.front();
                    if (std::get<0>(k) != dimension || std::get<1>(k) != cx || std::get<3>(k) != cz)
                        break;
                    queue.pop();
                    if (!requestedSlots.contains(k)) continue;
                    ys[used++] = std::get<2>(k);
                    inflight[k] = now;
                }
                count = static_cast<int>(used);
                for (size_t j = 1; j < used; j++) {
                    if (ys[j] != ys[j - 1] + 1) {
                        for (size_t k = j; k < used; k++) {
                            auto rk = std::make_tuple(dimension, cx, ys[k], cz);
                            inflight.erase(rk);
                            queue.push(rk);
                        }
                        count = static_cast<int>(j);
                        break;
                    }
                }
            }
            if (count == 0) continue;
            SubchunkRequestPacket req;
            req.requests.reserve(static_cast<size_t>(count));
            req.dimension = dimension;
            req.origin = {cx, 0, cz};
            for (int i = 0; i < count; i++)
                req.requests.push_back({0, static_cast<int8_t>(firstY + i), 0});
            Send(req);
            statRequestsSent += count;
        }
        LogChunkStats();
    }

    void GameSession::LogChunkStats() {
        auto now = std::chrono::steady_clock::now();
        if (now - lastStatLog < std::chrono::seconds(3))
            return;
        lastStatLog = now;
        if (statLevelChunks == 0 && statRequestsSent == 0)
            return;
        Log("chunk",
            "stats: levelChunks={} requestsSent={} replies={} subChunksApplied={} failed={} "
            "results[0..6,other]={},{},{},{},{},{},{},{} queued={}+{} lodOnly={} inflight={} blocksKnown={} blobs hit={} miss={} wire={}KB",
            statLevelChunks, statRequestsSent, statSubChunkReplies, statSubChunksApplied.load(),
            statSubChunksFailed, statResult[0], statResult[1], statResult[2], statResult[3], statResult[4],
            statResult[5], statResult[6], statResult[7], reqQueue.size(), reqQueueFar.size(),
            netLevel.lodOnlyCount.load(), inflight.size(), BlockPalette::Instance().Count(),
            statBlobHit.load(), statBlobMiss.load(), rxWireBytes.load() / 1024);
    }

}
