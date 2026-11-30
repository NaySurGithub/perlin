#include "client/systems/multiplayer/BedrockSession.hpp"
#include "client/systems/multiplayer/handlers/HandlerSupport.hpp"
#include "network/FriendWorld.hpp"
#include "network/Stream.hpp"
#include "util/Json.hpp"
#include "util/SimClock.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/selftest/ItemFixtures.hpp"
#include "client/selftest/MovementProtocolFixtures.hpp"
#include "util/VarInt.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
    int failures = 0;

    void Check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            failures++;
        }
    }

    template <class P> void Inject(perlin::BedrockSession& s, const P& packet) {
        s.InjectIncoming(P::kId, perlin::net::Encode(packet));
    }

    void ServerHandshakeAdmission() {
        using namespace perlin;
        ClientIdentity server;
        const std::string header = R"({"alg":"ES384","x5u":")" + server.PublicKeyB64() + "\"}";
        const std::string payload = R"({"salt":")" + B64Standard("0123456789abcdef") + "\"}";
        const std::string message = B64Url(header) + "." + B64Url(payload);
        std::vector<uint8_t> signature;
        const bool signedToken = server.Sign(message, signature);
        Check(signedToken, "the handshake fixture creates a signed server token");
        if (!signedToken)
            return;
        const proto::ServerToClientHandshakePacket hello{message + "." + B64Url(signature.data(), signature.size())};

        BedrockSession session;
        unsigned acknowledgements = 0;
        session.SetSentTap([&](uint32_t id, const auto&) {
            if (id == proto::ClientToServerHandshakePacket::kId)
                ++acknowledgements;
        });
        Inject(session, hello);
        Check(acknowledgements == 0 && !MovementProtocolTestAccess::EncryptionActive(session),
              "a server handshake outside login cannot activate a cipher or send an acknowledgement");
        session.BeginReplayMode("server-handshake", 0, kBedrockProtocol);
        MovementProtocolTestAccess::PrepareRakHandshake(session);
        Inject(session, hello);
        Check(acknowledgements == 1 && MovementProtocolTestAccess::EncryptionActive(session) &&
                  session.GetState() == BedrockSession::State::WaitingPlayStatus,
              "the expected handshake installs the cipher before continuing to wait for login status");
        Inject(session, hello);
        Check(acknowledgements == 1 && MovementProtocolTestAccess::EncryptionActive(session),
              "a second handshake cannot restart the active cipher");
        session.SetSentTap({});
    }

    void UpdateEquipmentInventory() {
        using namespace perlin;
        BedrockSession session;
        unsigned replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        proto::UpdateEquipmentPacket equipment;
        equipment.windowId = static_cast<proto::WindowID>(9);
        equipment.windowType = proto::WindowType::Horse;
        equipment.size = 2;
        equipment.entityId = -39;
        equipment.inventory.bytes = {
            10, 0, 9, 5, 's', 'l', 'o', 't', 's', 10, 2,
            3, 10, 's', 'l', 'o', 't', 'N', 'u', 'm', 'b', 'e', 'r', 0,
            9, 13, 'a', 'c', 'c', 'e', 'p', 't', 'e', 'd', 'I', 't', 'e', 'm', 's', 10, 2,
            10, 8, 's', 'l', 'o', 't', 'I', 't', 'e', 'm',
            8, 4, 'N', 'a', 'm', 'e', 15, 'm', 'i', 'n', 'e', 'c', 'r', 'a', 'f', 't', ':', 's', 't', 'i', 'c', 'k',
            0, 0, 0, 0,
        };
        Inject(session, equipment);
        Check(!session.TakeHorseOpened(), "equipment cannot open a window without an active local player");
        session.BeginReplayMode("mount-equipment", 7, kBedrockProtocol);
        Inject(session, equipment);
        Check(!session.TakeHorseOpened(), "equipment cannot open a window for a missing unique actor ID");

        proto::AddEntityPacket horse;
        horse.uniqueId = equipment.entityId;
        horse.runtimeId = 44;
        horse.entityType = "minecraft:horse";
        Inject(session, horse);
        Inject(session, equipment);
        const auto view = session.GetInventory();
        Check(session.TakeHorseOpened() && view.horseOpen && view.horseEntity == 44 && replies == 0,
              "equipment opens the native mount window for the resolved runtime actor without replying");
        Check(!session.TakeHorseOpened(), "the window event is consumed once by the inventory screen");

        proto::ItemRegistryPacket registry;
        auto& stick = registry.itemstates.emplace_back();
        stick.name = "minecraft:stick";
        stick.runtimeId = 5;
        auto& saddle = registry.itemstates.emplace_back();
        saddle.name = "minecraft:saddle";
        saddle.runtimeId = 6;
        Inject(session, registry);
        proto::InventoryContentPacket inventory;
        inventory.windowId = proto::WindowIDVarint::Inventory;
        for (int id : {5, 6}) {
            auto& item = inventory.input.emplace_back();
            item.networkId = static_cast<int16_t>(id);
            item.count = 1;
            item.hasStackId = true;
            item.stackId = id;
            item.extra = proto::ItemExtraDataWithoutBlockingTick{};
        }
        Inject(session, inventory);
        session.InvHotbarKey(BedrockSession::kInvHorse0, 1);
        session.InvPump();
        Check(replies == 0 && session.GetInventory().horse[0].Empty(),
              "the advertised slot rejects an item outside the named equipment list");
        session.InvHotbarKey(BedrockSession::kInvHorse0, 0);
        session.InvPump();
        Check(replies == 1 && session.GetInventory().horse[0].name == "minecraft:stick",
              "the advertised slot accepts the named item through normal inventory input");
        session.SetSentTap({});
    }

    void PlayerSkinUpdate() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("player-skin", 7, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        proto::PlayerSkinPacket update;
        update.uuid.bytes[0] = 1;
        update.skin.skinId = "new-skin";
        update.skin.skinData = {1, 1, {255, 0, 0, 255}};
        update.skin.skinResourcePack = R"({"geometry":{"default":"geometry.custom"}})";
        update.skin.geometryData = R"({"minecraft:geometry":[{"description":{"identifier":"geometry.custom"}}]})";

        const std::string uuid = handlers::UuidKey(update.uuid);
        session.Entities().AddPlayer(8, 42, uuid, "Alex", {}, 0, 0, 0, 0, "");
        Inject(session, update);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && !actor.skin && session.PlayerList().empty(),
              "skin updates require a UUID already present in the player list");

        proto::PlayerListPacket players;
        proto::PlayerRecord& player = players.records.emplace_back();
        player.type = proto::PlayerRecordType::Add;
        player.uuid = update.uuid;
        player.entityUniqueId = 42;
        player.username = "Alex";
        player.skinData.skinId = "old-skin";
        Inject(session, players);
        Check(session.Entities().Find(8, actor) && actor.skin && actor.skin->skinId == "old-skin",
              "skin fixture establishes an existing roster entry and rendered actor");

        update.skin.geometryData = R"({"minecraft:geometry":[{"description":{"identifier":"geometry.other"}}]})";
        Inject(session, update);
        Check(session.Entities().Find(8, actor) && actor.skin && actor.skin->skinId == "old-skin",
              "a custom skin with a missing default geometry keeps the previous skin");

        update.skin.geometryData = R"({"minecraft:geometry":[{"description":{"identifier":"geometry.custom"}}]})";
        Inject(session, update);
        const auto roster = session.PlayerList();
        Check(session.Entities().Find(8, actor) && actor.skin && actor.skin->skinId == "new-skin" &&
                  roster.size() == 1 && roster[0].skin == actor.skin,
              "matching modern geometry updates both the roster and the live actor");

        update.skin.skinId = "legacy-skin";
        update.skin.geometryData = R"({"geometry.custom":{}})";
        Inject(session, update);
        Check(session.Entities().Find(8, actor) && actor.skin && actor.skin->skinId == "legacy-skin",
              "a matching legacy geometry key also permits the skin update");

        update.skin.skinId = "classic-skin";
        update.skin.skinResourcePack = R"({"geometry":{"default":"geometry.humanoid.customSlim"}})";
        update.skin.geometryData.clear();
        Inject(session, update);
        Check(session.Entities().Find(8, actor) && actor.skin && actor.skin->skinId == "classic-skin" &&
                  replies == 0,
              "built-in classic geometry can use an empty definition and sends no reply");
    }

    void AddPlayerSpawn() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("add-player", 0, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });

        proto::AddPlayerPacket spawn;
        spawn.runtimeId = 8;
        spawn.uniqueId = 42;
        spawn.uuid.bytes[0] = 1;
        spawn.username = "Alex";
        spawn.position = {2.5f, 65.0f, -3.0f};
        spawn.velocity = {0.25f, 0.5f, -0.25f};
        spawn.pitch = 25.0f;
        spawn.yaw = 45.0f;
        spawn.headYaw = 35.0f;
        spawn.links.push_back(proto::Link{.riddenEntityId = 50, .riderEntityId = 42, .type = 1});
        Inject(session, spawn);
        entity::Entity actor;
        Check(!session.Entities().Find(8, actor), "AddPlayer waits for a local player");

        session.BeginReplayMode("add-player", 7, kBedrockProtocol);
        session.Entities().AddEntity(9, 50, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        Inject(session, spawn);
        Check(session.Entities().FindUnique(42, actor) && actor.runtimeId == 8 && actor.isPlayer &&
                  actor.name == "Alex" && actor.pos == glm::dvec3(2.5, 65, -3) &&
                  actor.vel == glm::dvec3(0.25, 0.5, -0.25) && actor.pitch == 25 && actor.yaw == 45 &&
                  actor.headYaw == 35 && actor.vehicleUid == 50,
              "AddPlayer applies spawn position, motion, facing and vehicle link");

        auto second = spawn;
        second.runtimeId = 10;
        second.uniqueId = 43;
        second.uuid.bytes[0] = 2;
        second.links.clear();
        Inject(session, second);
        Check(session.Entities().Find(8, actor) && session.Entities().Find(10, actor),
              "AddPlayer keeps players with different unique IDs and UUIDs");

        auto replacement = spawn;
        replacement.runtimeId = 11;
        replacement.uuid = second.uuid;
        replacement.links.clear();
        Inject(session, replacement);
        Check(!session.Entities().Find(8, actor) && !session.Entities().Find(10, actor) &&
                  !session.Entities().FindUnique(43, actor) && session.Entities().FindUnique(42, actor) &&
                  actor.runtimeId == 11 && actor.vehicleUid == 0,
              "AddPlayer retires prior actors identified by either unique ID or UUID");

        replacement.runtimeId = 7;
        Inject(session, replacement);
        Check(!session.Entities().Find(7, actor) && session.Entities().Find(11, actor) && replies == 0,
              "AddPlayer leaves the local actor alone and sends no reply");
        session.SetSentTap({});
    }

    void MoveActorDelta() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("move-actor-delta", 7, kBedrockProtocol);
        session.Entities().AddEntity(8, 42, "minecraft:zombie", {0, 5, -3}, 0, 0, 0, 0, 1, 0, 0, 0);
        session.Entities().TickInterpolation();
        unsigned replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        constexpr uint32_t id = proto::MoveEntityDeltaPacket::kId;
        const std::vector<uint8_t> forced{8, 1, 0, 0, 0x80, 0x40, 0, 0, 1, 0xe0, 1, 0xc0,
                                          1, 0xa0, 1, 1, 0, 0, 0};
        session.InjectIncoming(id, forced);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.pos == glm::dvec3(4, 5, -3) &&
                  actor.pitch == -45 && actor.yaw == -90 && actor.headYaw == -135 && actor.onGround,
              "MoveActorDelta snaps a forced remote actor and uses signed packed angles");

        const std::vector<uint8_t> partial{8, 1, 0, 0, 0, 0x41, 0, 0, 0, 0, 0, 1, 0, 0, 0, 4};
        session.InjectIncoming(id, partial);
        session.Entities().TickInterpolation();
        Check(session.Entities().Find(8, actor) && actor.pos == glm::dvec3(5, 5, -3) &&
                  actor.netPos == glm::dvec3(8, 5, -3) &&
                  actor.pitch == -45 && actor.yaw == -90 && actor.headYaw == -135,
              "MoveActorDelta retains omitted axes and advances one tick of the supplied duration");

        auto unknown = forced;
        unknown.front() = 9;
        session.InjectIncoming(id, unknown);
        Check(!session.Entities().Find(9, actor) && replies == 0,
              "MoveActorDelta ignores an unknown actor and sends no reply");
        session.SetSentTap({});
    }

    void RemoveActorRiders() {
        using namespace perlin;
        BedrockSession session;
        session.Entities().AddEntity(8, 80, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        proto::RemoveEntityPacket removal;
        removal.entityIdSelf = 80;
        Inject(session, removal);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor), "RemoveEntity requires an active world");

        session.BeginReplayMode("remove-vehicle", 7, kBedrockProtocol);
        session.Entities().AddPlayer(9, 90, "remote", "Remote", {}, 0, 0, 0, entity::flag::Riding, "");
        Inject(session, proto::SetEntityLinkPacket{.link = {.riddenEntityId = 80, .type = 1}});
        Inject(session, proto::SetEntityLinkPacket{.link = {.riddenEntityId = 80, .riderEntityId = 90, .type = 2}});
        Check(session.RidingUid() == 80 && session.RidingAsDriver() && session.Entities().Find(9, actor) &&
                  actor.vehicleUid == 80,
              "local and remote riders start attached to the vehicle");

        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        removal.entityIdSelf = 8;
        Inject(session, removal);
        Check(session.RidingUid() == 80 && session.Entities().Find(8, actor),
              "RemoveEntity resolves the transmitted unique ID");
        removal.entityIdSelf = 80;
        Inject(session, removal);
        Inject(session, removal);
        Check(!session.Entities().Find(8, actor) && session.Entities().Find(9, actor) && actor.vehicleUid == 0 &&
                  !actor.Has(entity::flag::Riding) && session.RidingUid() == 0 && !session.RidingAsDriver() &&
                  replies == 0,
              "removing a vehicle dismounts each rider and sends no reply");
        session.SetSentTap({});
    }

    void LiveAttributeLimits() {
        using namespace perlin;
        BedrockSession session;
        proto::PlayerAttributesEntry health;
        health.name = "minecraft:health";
        health.min = 2;
        health.max = 20;
        health.current = 18;
        health.defaultMax = 20;
        health.default_ = 20;
        health.modifiers.push_back(proto::PlayerAttributesEntryModifiersEntry{.amount = 6, .operation = 3});
        proto::UpdateAttributesPacket packet;
        packet.runtimeEntityId = 7;
        packet.attributes = {health};
        Inject(session, packet);
        Check(!session.GetVitals().known, "UpdateAttributes waits for the local actor before updating vitals");

        session.BeginReplayMode("live-attribute-limits", 7, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        Inject(session, packet);
        Check(session.GetVitals().known && session.GetVitals().health == 6,
              "UpdateAttributes applies a maximum modifier to local health");

        session.Entities().AddEntity(8, 80, "minecraft:pig", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        packet.runtimeEntityId = 8;
        Inject(session, packet);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.health == 6 && actor.attributes.contains(health.name) &&
                  actor.attributes.at(health.name).value == 6,
              "UpdateAttributes applies the same bound to a remote mob’s health and attribute store");

        packet.attributes.front().modifiers.clear();
        packet.attributes.front().current = 1;
        Inject(session, packet);
        Check(session.Entities().Find(8, actor) && actor.health == 2,
              "UpdateAttributes applies the transmitted minimum to remote health");

        session.Entities().AddItem(9, 90, {}, "minecraft:stick", 1, 0, 0, false);
        packet.runtimeEntityId = 9;
        Inject(session, packet);
        Check(session.Entities().Find(9, actor) && actor.attributes.empty() && replies == 0,
              "UpdateAttributes ignores dropped items and sends no reply");
        session.SetSentTap({});
    }

    void NetworkStackLatency() {
        using namespace perlin;
        constexpr uint32_t packetId = proto::NetworkStackLatencyPacket::kId;
        const std::vector<uint8_t> echo{0x34, 0x12, 0x78, 0x56, 0xbc, 0x9a, 0xf0, 0xde, 1};
        auto nonServer = echo;
        nonServer.back() = 0;
        for (int protocol : {2193, kBedrockProtocol}) {
            BedrockSession session;
            session.BeginReplayMode("network-stack-latency", 7, protocol);
            std::vector<std::vector<uint8_t>> replies;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                Check(id == packetId, "latency: sends only a latency reply");
                replies.push_back(bytes);
            });

            session.InjectIncoming(packetId, nonServer);
            Check(replies.empty(), "latency: non-server packet sends no reply");
            session.InjectIncoming(packetId, echo);
            Check(replies.size() == 1 && replies.front() == echo,
                  "latency: one immediate reply preserves timestamp and keeps the server flag");
            session.SetSentTap({});
        }
    }

    void NetworkSettingsCompression() {
        using namespace perlin;
        struct CaptureTransport : Transport {
            std::vector<std::vector<uint8_t>> sent;
            NetherNetServerInfo info;
            void Disconnect() override {}
            bool SendReliable(const std::vector<uint8_t>& data) override {
                sent.push_back(data);
                return true;
            }
            bool SendUnreliable(const std::vector<uint8_t>&) override { return false; }
            bool TryReceive(std::vector<uint8_t>&) override { return false; }
            bool IsConnected() const override { return true; }
            std::string LastError() const override { return {}; }
            const NetherNetServerInfo& Info() const override { return info; }
        };
        struct Negotiation {
            int protocol;
            uint16_t algorithm;
            bool compressionHeader;
            std::string_view nonce;
        };
        const std::array cases{
            Negotiation{2193, 2, false, {}}, Negotiation{2193, 0, true, {}},
            Negotiation{2225, 65535, false, {}}, Negotiation{2225, 0, true, "fixture-friend-nonce"},
        };
        for (const auto& [protocol, algorithm, compressionHeader, nonce] : cases) {
            BedrockSession session;
            session.BeginReplayMode("network-settings-compression", 0, protocol);
            if (!nonce.empty()) {
                auto lease = std::make_shared<friendworld::Lease>();
                lease->nonce = nonce;
                session.SetFriendLease(std::move(lease));
            }
            auto capture = std::make_unique<CaptureTransport>();
            auto& transport = *capture;
            MovementProtocolTestAccess::NetworkSettingsTransport(session, std::move(capture));

            const uint8_t threshold = compressionHeader ? 0 : 1;
            MovementProtocolTestAccess::HandleBatch(session, {
                12, 0x8f, 1, // Frame length and NetworkSettings packet ID.
                threshold, 0, static_cast<uint8_t>(algorithm), static_cast<uint8_t>(algorithm >> 8),
                0, 0, 0, 0, 0, 0,
            });
            Check(session.GetState() == BedrockSession::State::WaitingPlayStatus && transport.sent.size() == 1,
                  "network settings: a valid negotiation immediately sends one login");
            if (transport.sent.size() == 1) {
                const auto& batch = transport.sent.front();
                const size_t envelope = compressionHeader ? 1 : 0;
                if (batch.size() > envelope) {
                    wire::Reader frame(batch.data() + envelope, batch.size() - envelope);
                    uint32_t payloadSize = 0, packetId = 0;
                    const bool framed = (!compressionHeader || batch[0] == 0xff) &&
                        frame.ReadVarUint32(payloadSize) && payloadSize == frame.Remaining() &&
                        frame.ReadVarUint32(packetId) && packetId == proto::LoginPacket::kId;
                    Check(framed, "network settings: login uses the negotiated batch framing");
                    if (framed) {
                        net::ReadStream content(frame.Cursor(), frame.Remaining());
                        proto::LoginPacket login;
                        Check(proto::Read(content, login) && content.remaining() == 0 &&
                                  login.protocolVersion == protocol && !login.tokens.identity.empty(),
                              "Login contains the negotiated protocol and the complete identity token");
                        const auto& jwt = login.tokens.client;
                        const size_t start = jwt.find('.');
                        const size_t end = start == std::string::npos ? start : jwt.find('.', start + 1);
                        auto claims = end == std::string::npos ? std::nullopt
                            : json::Document::Parse(B64UrlDecode(jwt.substr(start + 1, end - start - 1)));
                        Check(claims && (nonce.empty() ? !claims->root().contains("Nonce")
                                                       : claims->root()["Nonce"].str() == nonce),
                              "Login includes the join nonce only when supplied by the connection");
                    }
                } else {
                    Check(false, "network settings: login has a framed payload");
                }
            }
            int decodedDifficulty = -1;
            session.On<proto::SetDifficultyPacket>([&](const auto& packet) { decodedDifficulty = packet.difficulty; });
            std::vector<uint8_t> difficulty{2, 60, 3};
            if (compressionHeader)
                difficulty.insert(difficulty.begin(), 0xff);
            MovementProtocolTestAccess::HandleBatch(session, difficulty);
            Check(decodedDifficulty == 3,
                  "network settings: subsequent packets decode with the negotiated batch framing");
        }

        BedrockSession session;
        session.BeginReplayMode("encrypted-client-handshake", 0, kBedrockProtocol);
        auto capture = std::make_unique<CaptureTransport>();
        auto& transport = *capture;
        MovementProtocolTestAccess::NetworkSettingsTransport(session, std::move(capture));
        const auto& client = MovementProtocolTestAccess::RakHandshakeIdentity(session);
        proto::NetworkSettingsPacket settings;
        settings.compressionAlgorithm = proto::NetworkSettingsPacketCompressionAlgorithm::None;
        Inject(session, settings);
        Check(transport.sent.size() == 1, "the negotiated connection sends Login before the client handshake");
        transport.sent.clear();

        MovementProtocolTestAccess::HandleBatch(session, {1, 4});
        Check(transport.sent.empty() && session.GetState() == BedrockSession::State::WaitingPlayStatus,
              "the serverbound handshake has no effect when received from the server");

        const auto signedHandshake = [](const ClientIdentity& identity) {
            const auto header = R"({"alg":"ES384","x5u":")" + identity.PublicKeyB64() + "\"}";
            const auto payload = R"({"salt":")" + B64Standard("test-salt-client-handshake") + "\"}";
            const auto message = B64Url(header) + "." + B64Url(payload);
            std::vector<uint8_t> signature;
            if (!identity.Sign(message, signature))
                return std::string{};
            return message + "." + B64Url(signature.data(), signature.size());
        };
        ClientIdentity server;
        const proto::ServerToClientHandshakePacket handshake{signedHandshake(server)};
        PacketCipher serverCipher;
        std::string error;
        Check(!handshake.token.empty() && serverCipher.InitFromHandshake(server, signedHandshake(client), error),
              "the fixture derives matching encryption from the two test identities");
        if (handshake.token.empty() || !serverCipher.Active())
            return;

        const auto body = net::Encode(handshake);
        std::vector<uint8_t> batch;
        wire::WriteVarUint32(batch, static_cast<uint32_t>(body.size() + 1));
        wire::WriteVarUint32(batch, handshake.kId);
        batch.insert(batch.end(), body.begin(), body.end());
        MovementProtocolTestAccess::HandleBatch(session, batch);
        std::vector<uint8_t> decrypted;
        Check(transport.sent.size() == 1 && serverCipher.Decrypt(transport.sent.front(), decrypted) &&
                  decrypted == std::vector<uint8_t>{1, 4},
              "the first encrypted outbound frame contains exactly one empty ClientToServerHandshake");
    }

    void AddActorSpawn() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("add-actor", 0, kBedrockProtocol);
        proto::AddEntityPacket packet;
        packet.uniqueId = 40;
        packet.runtimeId = 8;
        packet.entityType = "minecraft:pig";
        packet.position = {4.0f, 67.0f, 5.0f};
        packet.velocity = {0.25f, -0.5f, 0.125f};
        packet.pitch = 5;
        packet.yaw = 35;
        packet.headYaw = 45;
        packet.attributes.push_back(proto::EntityAttributesEntry{.name = "minecraft:health", .min = 0,
                                                                 .value = 8, .max = 10});
        Inject(session, packet);
        entity::Entity actor;
        Check(!session.Entities().Find(8, actor), "AddEntity waits for a local player");

        session.BeginReplayMode("add-actor", 7, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        session.Entities().AddEntity(9, 50, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        packet.links.push_back(proto::Link{.riddenEntityId = 50, .riderEntityId = 40, .type = 2});
        Inject(session, packet);
        Check(session.Entities().FindUnique(40, actor) && actor.runtimeId == 8 && actor.type == packet.entityType &&
                  actor.pos == glm::dvec3(4, 67, 5) && actor.vel == glm::dvec3(0.25, -0.5, 0.125) &&
                  actor.pitch == 5 && actor.yaw == 35 && actor.headYaw == 45 && actor.health == 8 &&
                  actor.vehicleUid == 50,
              "AddEntity applies spawn transform, velocity, health and the embedded vehicle link");

        packet.runtimeId = 10;
        packet.links.clear();
        packet.passengerOfBlock = proto::PassengerOfBlockData{.blockPosition = {3, -12, -5},
                                                            .offset = {0.25f, 0.75f, -0.5f}, .rotation = 90};
        Inject(session, packet);
        Check(!session.Entities().Find(8, actor) && session.Entities().FindUnique(40, actor) && actor.runtimeId == 10 &&
                  actor.pos == glm::dvec3(3.25, -11.25, -5.5) && actor.vel == glm::dvec3(0) &&
                  actor.yaw == 90 && actor.headYaw == 90 && actor.vehicleUid == 0 && replies == 0,
              "AddEntity replaces the old unique actor, applies the block seat and sends no reply");
        session.SetSentTap({});
    }

    void AddItemEntitySpawn() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("add-item-entity", 0, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        proto::ItemRegistryPacket registry;
        proto::ItemstatesEntry star;
        star.name = "minecraft:nether_star";
        star.runtimeId = 21;
        registry.itemstates.push_back(star);
        Inject(session, registry);

        proto::AddItemEntityPacket spawn;
        spawn.entityIdSelf = 42;
        spawn.runtimeEntityId = 8;
        spawn.item.networkId = 21;
        spawn.item.count = 2;
        spawn.position = {2.5f, 65, -3.0f};
        spawn.velocity = {0.25f, 0.5f, -0.25f};
        proto::MetadataDictionaryEntry scale;
        scale.key = proto::MetadataDictionaryEntryKey::Scale;
        scale.type = proto::MetadataDictionaryEntryType::Float;
        scale.value.emplace<4>().emplace<4>(1.5f);
        spawn.metadata = {scale};
        Inject(session, spawn);
        entity::Entity actor;
        Check(!session.Entities().Find(8, actor), "AddItemEntity waits for a local player");

        session.BeginReplayMode("add-item-entity", 7, kBedrockProtocol);
        Inject(session, registry);
        Inject(session, spawn);
        Check(session.Entities().FindUnique(42, actor) && actor.runtimeId == 8 && actor.isItem &&
                  actor.itemName == "minecraft:nether_star" && actor.itemCount == 2 && actor.itemEnchanted &&
                  actor.pos == glm::dvec3(2.5, 65, -3) && actor.vel == glm::dvec3(0.25, 0.5, -0.25) &&
                  actor.scale == 1.5f,
              "AddItemEntity installs the item stack appearance, position, velocity and actor metadata");

        spawn.runtimeEntityId = 9;
        spawn.item.count = 1;
        spawn.metadata.clear();
        Inject(session, spawn);
        Check(!session.Entities().Find(8, actor) && session.Entities().FindUnique(42, actor) &&
                  actor.runtimeId == 9 && actor.itemCount == 1 && actor.scale == 1.0f && replies == 0,
              "AddItemEntity retires the previous unique actor and sends no reply");
        session.SetSentTap({});
    }

    void EquipmentHandSelection() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("equipment-hands", 0, kBedrockProtocol);
        std::vector<std::vector<uint8_t>> sent;
        session.SetSentTap([&](uint32_t id, const auto& body) {
            Check(id == proto::MobEquipmentPacket::kId, "equipment sends only MobEquipment");
            sent.push_back(body);
        });
        Check(!session.SelectHotbarSlot(2) && sent.empty(), "hotbar selection needs a local player");
        session.BeginReplayMode("equipment-hands", 7, kBedrockProtocol);
        proto::ItemRegistryPacket registry;
        proto::ItemstatesEntry bow, apple;
        bow.name = "minecraft:bow";
        bow.runtimeId = 21;
        apple.name = "minecraft:apple";
        apple.runtimeId = 22;
        registry.itemstates = {bow, apple};
        Inject(session, registry);
        session.Entities().AddPlayer(8, 80, "remote", "Remote", {}, 0, 0, 0, 0, bow.name);
        session.Entities().AddEntity(9, 90, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);

        proto::MobEquipmentPacket equipment;
        equipment.runtimeEntityId = 8;
        equipment.item.networkId = apple.runtimeId;
        equipment.item.count = 1;
        equipment.slot = 2;
        equipment.selectedSlot = 0;
        equipment.windowId = proto::WindowID::Inventory;
        Inject(session, equipment);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.mainHand == bow.name,
              "remote player equipment updates the inventory slot, preserving another selected slot");
        equipment.slot = 3;
        equipment.selectedSlot = 2;
        equipment.item = {};
        Inject(session, equipment);
        Check(session.Entities().Find(8, actor) && actor.mainHand == apple.name,
              "remote player holds the item in the newly selected slot");
        equipment.windowId = proto::WindowID::First;
        equipment.slot = 2;
        Inject(session, equipment);
        Check(session.Entities().Find(8, actor) && actor.mainHand == apple.name,
              "remote player ignores equipment from an unrelated window");

        equipment.runtimeEntityId = 9;
        equipment.item.networkId = bow.runtimeId;
        equipment.item.count = 1;
        equipment.slot = 1;
        Inject(session, equipment);
        Check(session.Entities().Find(9, actor) && actor.offHand == bow.name && actor.mainHand.empty(),
              "mob equipment uses the transmitted hand slot");
        equipment.windowId = proto::WindowID::Offhand;
        equipment.slot = 0;
        equipment.item = {};
        Inject(session, equipment);
        Check(session.Entities().Find(9, actor) && actor.offHand.empty() && sent.empty(),
              "the offhand window forces offhand and received equipment sends no reply");

        proto::InventorySlotPacket inventory;
        inventory.windowId = proto::WindowIDVarint::Inventory;
        inventory.slot = 2;
        inventory.item.networkId = apple.runtimeId;
        inventory.item.count = 1;
        Inject(session, inventory);
        Check(session.SelectHotbarSlot(2) && sent.size() == 1 && session.GetInventory().selected == 2,
              "local hotbar selection sends one equipment update");
        if (sent.size() == 1) {
            net::ReadStream stream(sent.front().data(), sent.front().size());
            proto::MobEquipmentPacket outbound;
            Check(proto::Read(stream, outbound) && stream.remaining() == 0 && outbound.runtimeEntityId == 7 &&
                      outbound.windowId == proto::WindowID::Inventory && outbound.slot == 2 &&
                      outbound.selectedSlot == 2 && outbound.item.networkId == apple.runtimeId,
                  "local selection sends the local runtime ID, actual stack and both selected slot fields");
        }
        session.SetSentTap({});
    }

    void MotionPredictionHints() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("motion-prediction-hints", 7, 2225);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::EntityEventPacket hurt;
        hurt.runtimeEntityId = 7;
        hurt.eventId = proto::EntityEventPacketEventId::HurtAnimation;
        Inject(session, hurt);
        const auto initial = session.LatestHurtSource();

        proto::MotionPredictionHintsPacket hint;
        hint.entityRuntimeId = 7;
        hint.velocity = {0.5f, 0.25f, 0.0f};
        hint.onGround = true;
        Inject(session, hint);
        const auto actual = session.LatestHurtSource();
        BedrockSession::ServerMotion motion;
        Check(session.HurtCount() == 1 && actual.serial == initial.serial && !actual.known,
              "motion prediction hints: the packet does not create a directional hurt effect");
        Check(!session.TakeServerMotion(motion) && replies == 0,
              "motion prediction hints: no local impulse or network acknowledgement");
        session.SetSentTap({});
    }

    void WorldTemplateUnlock() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("world-template-unlock", 0, kBedrockProtocol);
        constexpr uint32_t id = proto::SimpleEventPacket::kId;
        session.InjectIncoming(id, {3, 0});
        Check(!session.World().known, "SimpleEvent cannot unlock a world that has not started");

        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.enableCommands = false;
        start.isWorldTemplateOptionLocked = true;
        Inject(session, start);
        Check(session.World().known && session.World().templateOptionsLocked,
              "StartGame stores the initial template lock");
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        session.InjectIncoming(id, {1, 0});
        Check(session.World().templateOptionsLocked && !session.World().commandsEnabled,
              "SimpleEvent enable-commands subtype has no effect");
        session.InjectIncoming(id, {3});
        Check(session.World().templateOptionsLocked, "a truncated SimpleEvent does not unlock the template");
        session.InjectIncoming(id, {3, 0});
        session.InjectIncoming(id, {3, 0});
        Check(!session.World().templateOptionsLocked && !session.World().commandsEnabled && replies == 0,
              "SimpleEvent clears the template lock once and sends no reply");
        session.SetSentTap({});
    }

    void OnScreenTextureAnimation() {
        using namespace perlin;
        BedrockSession session;
        constexpr auto id = proto::OnScreenTextureAnimationPacket::kId;
        session.BeginReplayMode("screen-texture-animation", 0, 2225);
        session.InjectIncoming(id, {31, 0, 0, 0});
        Check(!session.CurrentScreenTextureAnimation(), "screen texture animation needs a local player");

        session.BeginReplayMode("screen-texture-animation", 7, 2225);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        session.InjectIncoming(id, {31, 0, 0, 0});
        session.InjectIncoming(id, {11, 0, 0, 0});
        const auto first = session.CurrentScreenTextureAnimation();
        Check(first && first->effect == 31, "screen texture animation keeps the first received effect");
        for (int i = 0; i < 40; ++i)
            session.TickScreenTextureAnimations();
        const auto second = session.CurrentScreenTextureAnimation();
        Check(second && second->effect == 11 && second->progress == 0.0f && replies == 0,
              "screen texture animation starts the next effect after 40 ticks without a reply");
        session.BeginReplayMode("screen-texture-animation", 7, 2225);
        Check(!session.CurrentScreenTextureAnimation(), "reconnection clears prior screen texture animations");
        session.SetSentTap({});
    }

    void TextureShift() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("texture-shift", 7, kBedrockProtocol);
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.playerPosition = {0, 64, 0};
        Inject(session, start);
        session.InjectIncoming(proto::OnScreenTextureAnimationPacket::kId, {31, 0, 0, 0});
        const auto before = session.CurrentScreenTextureAnimation();
        Check(session.World().known && before && before->effect == 31, "texture shift starts with an active world and overlay");

        int replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        const auto worldSerial = session.WorldSerial();
        const std::vector<uint8_t> original{1, 4, 't', 'e', 's', 't', 1, 'a', 1, 'b', 2, 1, 'a', 1, 'b',
                                            0x80, 1, 0xac, 2, 1};
        for (uint8_t action : {1, 2, 3, 4}) {
            auto body = original;
            body.front() = action;
            proto::ClientboundTextureShiftPacket decoded;
            net::ReadStream wire(body.data(), body.size());
            Check(proto::Read(wire, decoded) && wire.remaining() == 0 && static_cast<uint8_t>(decoded.action) == action &&
                      decoded.collectionName == "test" && decoded.fromStep == "a" && decoded.toStep == "b" &&
                      decoded.allSteps == std::vector<std::string>{"a", "b"} && decoded.currentLengthTicks == 128 &&
                      decoded.totalLengthTicks == 300 && decoded.enabled,
                  "texture shift reads the literal operation, names, steps, durations and enabled flag");
            session.InjectIncoming(proto::ClientboundTextureShiftPacket::kId, body);
        }
        const auto after = session.CurrentScreenTextureAnimation();
        Check(before && after && before->effect == after->effect && before->progress == after->progress &&
                  session.GetState() == BedrockSession::State::InGame && session.WorldSerial() == worldSerial &&
                  replies == 0,
              "retail texture shift leaves the active world and overlay unchanged and emits no reply");
        session.SetSentTap({});
    }

    void PacketViolationWarning() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("packet-violation-warning", 7, 2225);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::PacketViolationWarningPacket warning;
        warning.severity = proto::PacketViolationWarningPacketSeverity::Terminating;
        warning.packetId = proto::PlayerAuthInputPacket::kId;
        warning.reason = "warning context";
        Inject(session, warning);
        Check(session.GetState() == BedrockSession::State::InGame &&
                  !session.GetDisconnectInfo().happened && replies == 0,
              "packet violation warning: a warning alone does not create a disconnect or reply");

        proto::DisconnectPacket disconnect;
        disconnect.message = "actual server disconnect";
        Inject(session, disconnect);
        const auto info = session.GetDisconnectInfo();
        Check(session.GetState() == BedrockSession::State::Failed && info.happened &&
                  info.message == disconnect.message && !info.connectionLost,
              "packet violation warning: the actual disconnect supplies the displayed reason");
        session.SetSentTap({});
    }

    void AbilityLayers() {
        using namespace perlin;
        using namespace perlin::proto;
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            BedrockSession session;
            session.BeginReplayMode("abilities", 7, protocol);
            MovementProtocolTestAccess::SetUniqueId(session, 71);
            int replies = 0;
            session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            UpdateAbilitiesPacket packet;
            packet.entityUniqueId = 71;
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(1);
            std::array<proto::AbilityLayers, 6> layers{};
            constexpr uint32_t all = (1u << 1) | (1u << 9) | (1u << 10) | (1u << 11) |
                                     (1u << 13) | (1u << 14) | (1u << 17) | (1u << 19);
            for (size_t i = 0; i < layers.size(); ++i)
                layers[i].type = static_cast<AbilityLayersType>(i);
            layers[0].allowed = layers[0].enabled = all;
            layers[0].flySpeed = .99f;
            layers[0].verticalFlySpeed = 9;
            layers[0].walkSpeed = .9f;
            layers[1].allowed = all;
            layers[1].enabled = (1u << 1) | (1u << 10);
            layers[1].flySpeed = .05f;
            layers[1].verticalFlySpeed = 1;
            layers[1].walkSpeed = .1f;
            layers[2].allowed = layers[2].enabled = (1u << 9) | (1u << 10) | (1u << 17);
            layers[3].allowed = (1u << 1) | (1u << 11) | (1u << 13);
            layers[3].enabled = 1u << 11;
            layers[3].flySpeed = .2f;
            layers[4].allowed = (1u << 9) | (1u << 14);
            layers[4].walkSpeed = .3f;
            layers[5].allowed = (1u << 10) | (1u << 19);
            layers[5].verticalFlySpeed = .4f;
            std::array<size_t, 6> order{0, 1, 2, 3, 4, 5};
            do {
                packet.abilities.clear();
                for (size_t i : order)
                    packet.abilities.push_back(layers[i]);
                Inject(session, packet);
                Check(!session.MayFly() && !session.MayMine() && session.Instabuild() &&
                          !session.IsFlying() && session.NoClip(),
                      "abilities: fixed native layer priority survives every packet order");
                Check(session.FlySpeed() == .2f && session.WalkSpeed() == .3f &&
                          (protocol == 944 || session.VFlySpeed() == .4f),
                      "abilities: each speed resolves independently from its highest set layer");
            } while (std::next_permutation(order.begin(), order.end()));

            // The second Commands record removes Mine/Instabuild from that
            // layer, exposing Base. It must not merge with the first record.
            packet.abilities.assign(layers.begin(), layers.end());
            proto::AbilityLayers replacement;
            replacement.type = AbilityLayersType::Commands;
            replacement.allowed = 1u << 13;
            replacement.flySpeed = .6f;
            packet.abilities.push_back(replacement);
            Inject(session, packet);
            Check(session.MayMine() && !session.Instabuild() && session.FlySpeed() == .6f,
                  "abilities: duplicate layer replaces omitted abilities as well as values");

            packet.abilities = {layers[1]};
            Inject(session, packet);
            Check(session.MayFly() && session.MayMine() && !session.NoClip() &&
                      !session.IsFlying() && !session.Instabuild() && session.FlySpeed() == .05f &&
                      session.WalkSpeed() == .1f,
                  "abilities: replacement packet removes previous overriding layers");
            packet.abilities[0].flySpeed = 0;
            packet.abilities[0].verticalFlySpeed = 0;
            packet.abilities[0].walkSpeed = 0;
            Inject(session, packet);
            Check(session.FlySpeed() == 0 && session.WalkSpeed() == 0 &&
                      (protocol == 944 || session.VFlySpeed() == 0),
                  "abilities: explicit zero speeds remain zero");

            packet.abilities.clear();
            Inject(session, packet);
            Check(session.MayMine() && !session.MayFly() && !session.IsFlying() &&
                      !session.Instabuild() && !session.NoClip() && session.FlySpeed() == 0 &&
                      session.VFlySpeed() == 0 && session.WalkSpeed() == 0,
                  "abilities: empty update restores permission layer and clears stale speeds");
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(0);
            Inject(session, packet);
            Check(!session.MayMine(), "abilities: visitor permission disables mining without a layer");
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(3);
            Inject(session, packet);
            Check(!session.MayMine(), "abilities: custom permission does not invent a mining grant");
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(1);
            layers[0].allowed = 1u << 1;
            layers[0].enabled = 0;
            packet.abilities = {layers[0]};
            Inject(session, packet);
            Check(session.MayMine(), "abilities: generated permission Base outranks Cache");

            // Native deserialization maps an unknown layer number to Base.
            replacement.type = static_cast<AbilityLayersType>(65535);
            replacement.allowed = (1u << 10) | (1u << 13);
            replacement.enabled = 1u << 10;
            replacement.flySpeed = .7f;
            packet.abilities = {replacement};
            Inject(session, packet);
            Check(session.MayFly() && !session.MayMine() && session.FlySpeed() == .7f,
                  "abilities: unknown layer maps to Base and replaces its permission abilities");
            const auto sequence = session.AbilitiesSeq();
            packet.entityUniqueId = 99;
            packet.abilities.clear();
            Inject(session, packet);
            Check(session.MayFly() && session.FlySpeed() == .7f && session.AbilitiesSeq() == sequence,
                  "abilities: other player update leaves local state untouched");
            packet.entityUniqueId = 0;
            Inject(session, packet);
            Check(session.MayFly() && session.AbilitiesSeq() == sequence,
                  "abilities: zero target is not a broadcast to the local player");
            packet.entityUniqueId = 71;
            auto truncated = net::Encode(packet);
            truncated.pop_back();
            session.InjectIncoming(UpdateAbilitiesPacket::kId, truncated);
            Check(session.MayFly() && session.AbilitiesSeq() == sequence,
                  "abilities: malformed update does not partially clear movement state");

            MovementProtocolTestAccess::ResetPlayerState(session);
            Check(!session.MayFly() && !session.IsFlying() && !session.NoClip() &&
                      !session.Instabuild() && session.MayMine() && session.FlySpeed() == .05f &&
                      session.VFlySpeed() == 1 && session.WalkSpeed() == .1f,
                  "abilities: transfer reset restores fresh player movement defaults");
            packet.abilities = {replacement};
            Inject(session, packet);
            session.BeginReplayMode("replacement", 8, protocol);
            Check(!session.MayFly() && session.FlySpeed() == .05f && session.VFlySpeed() == 1 &&
                      session.WalkSpeed() == .1f,
                  "abilities: replay replacement resets previous player overrides");
            Check(replies == 0, "abilities: server updates and resets emit no unsolicited reply");
            session.SetSentTap({});
        }
    }

    void PlayerAttributeLifecycle() {
        using namespace perlin;
        using namespace perlin::proto;
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            BedrockSession session;
            session.BeginReplayMode("attributes", 7, protocol);
            UpdateAttributesPacket attributes;
            attributes.runtimeEntityId = 7;
            attributes.tick = 41;
            PlayerAttributesEntry speed;
            speed.name = "minecraft:movement";
            speed.min = speed.defaultMin = 0;
            speed.max = speed.defaultMax = 1;
            speed.current = speed.default_ = .3f;
            PlayerAttributesEntryModifiersEntry modifier;
            modifier.id = "53f4775d-4f51-4327-9e07-7f3929cbe017";
            modifier.name = "Server movement adjustment";
            modifier.amount = .1f;
            modifier.operation = 0;
            modifier.operand = 2;
            modifier.serializable = true;
            speed.modifiers.push_back(modifier);
            attributes.attributes.push_back(speed);
            Inject(session, attributes);
            attributes.tick = 0;
            attributes.attributes[0].current = .4f;
            Inject(session, attributes);
            attributes.runtimeEntityId = 8;
            attributes.tick = 99;
            attributes.attributes[0].current = .9f;
            Inject(session, attributes);
            const auto events = session.TakeAttributeUpdates();
            Check(events.size() == 2 && events[0].tick == 41 && events[1].tick == 0 &&
                      events[0].attributes.size() == 1 && events[1].attributes.size() == 1 &&
                      events[0].attributes[0].current == .3f && events[1].attributes[0].current == .4f,
                  "attributes: queued local updates preserve stamp, arrival order and independent snapshots");
            Check(events.size() == 2 && events[0].attributes[0].modifiers.size() == 1 &&
                      events[0].attributes[0].modifiers[0].id == modifier.id &&
                      events[0].attributes[0].modifiers[0].amount == .1f &&
                      session.TakeAttributeUpdates().empty(),
                  "attributes: replay events preserve full modifiers and are consumed once");
            Check(!session.CaptureMovementAttribute().known,
                  "attributes: movement updates wait for history comparison before live mutation");
            for (const auto& event : events)
                session.ApplyAttributeUpdate(event);
            const auto original = session.CaptureMovementAttribute();
            auto replay = original;
            const float sprint = BedrockSession::PredictedMovementSpeed(replay, true);
            Check(original.known && original.value == .4f && replay.modifiers.size() == 2 &&
                      sprint > original.value && session.CaptureMovementAttribute().modifiers.size() == 1 &&
                      session.CaptureMovementAttribute().value == .4f,
                  "attributes: replay sprint evaluation does not mutate live server modifier state");

            SetEntityDataPacket metadata;
            metadata.runtimeEntityId = 7;
            metadata.tick = 12;
            const auto number = [&](MetadataDictionaryEntryKey key, float value) {
                MetadataDictionaryEntry entry;
                entry.key = key;
                entry.type = MetadataDictionaryEntryType::Float;
                entry.value.emplace<4>().emplace<4>(value);
                metadata.metadata.push_back(std::move(entry));
            };
            number(MetadataDictionaryEntryKey::Scale, 2);
            number(MetadataDictionaryEntryKey::BoundingboxWidth, 1);
            number(MetadataDictionaryEntryKey::BoundingboxHeight, 2.5f);
            number(MetadataDictionaryEntryKey::FreezingEffectStrength, .75f);
            MetadataDictionaryEntry flags;
            flags.key = MetadataDictionaryEntryKey::Flags;
            flags.type = MetadataDictionaryEntryType::Long;
            flags.value.emplace<1>((1ll << 16) | (1ll << 5));
            metadata.metadata.push_back(flags);
            MetadataDictionaryEntry playerFlags;
            playerFlags.key = MetadataDictionaryEntryKey::PlayerFlags;
            playerFlags.type = MetadataDictionaryEntryType::Int;
            playerFlags.value.emplace<4>().emplace<3>(2);
            metadata.metadata.push_back(playerFlags);
            Inject(session, metadata);
            UpdateClientInputLocksPacket locks;
            locks.locks = 512;
            Inject(session, locks);
            Check(session.ActorSize() == std::array<float, 2>{2, 5} && session.OwnScale() == 2 &&
                      session.Sleeping() && session.Invisible() && session.InputLocks() == (512u | 4u | 64u),
                  "attributes: size, sleeping, visibility and input locks are populated before reset");
            Check(session.TakeFreezeUpdates().size() == 1,
                  "attributes: server freezing update reaches the replay queue");
            Inject(session, metadata);
            attributes.runtimeEntityId = 7;
            Inject(session, attributes);
            MovementProtocolTestAccess::ResetPlayerState(session);
            Check(session.ActorSize() == std::array<float, 2>{.6f, 1.8f} && session.OwnScale() == 1 &&
                      !session.Sleeping() && !session.Invisible() && session.InputLocks() == 0 &&
                      !session.MovementAttribute() && !session.CaptureMovementAttribute().known &&
                      session.PredictedMovementSpeed(false) == .1f && session.TakeAttributeUpdates().empty() &&
                      session.TakeFreezeUpdates().empty() &&
                      (session.OwnActorFlags()[0] & FlagsMetadataFlags1::AffectedByGravity) != 0,
                  "attributes: player replacement clears old size, flags, modifier history and input restrictions");
            Inject(session, metadata);
            Inject(session, attributes);
            Inject(session, locks);
            session.BeginReplayMode("replacement", 8, protocol);
            Check(session.ActorSize() == std::array<float, 2>{.6f, 1.8f} && session.InputLocks() == 0 &&
                      !session.Sleeping() && !session.MovementAttribute() &&
                      session.TakeAttributeUpdates().empty() && session.TakeFreezeUpdates().empty(),
                  "attributes: replay replacement also clears previous movement metadata");
        }
    }

    void AnimateActorActions() {
        using namespace perlin;
        BedrockSession session;
        session.BeginReplayMode("animate-actor", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        session.SetPose(1, 64, 2, 0, 0);
        session.Entities().AddPlayer(8, 18, "peer", "Peer", {3, 64, 4}, 0, 0, 0, 0, "");
        session.Entities().SetSleeping(8, true);
        session.Entities().SetSleeping(8, true, true);

        proto::AnimatePacket animate;
        animate.runtimeEntityId = 8;
        animate.actionId = proto::AnimatePacketActionId::SwingArm;
        animate.hand = 1;
        Inject(session, animate);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.swingSerial == 0,
              "the offhand packet does not start the remote actor's ordinary arm swing");
        animate.hand = 0;
        Inject(session, animate);
        Check(session.Entities().Find(8, actor) && actor.swingSerial == 1,
              "a main hand animation starts one swing for the known actor");
        animate.actionId = proto::AnimatePacketActionId::WakeUp;
        Inject(session, animate);
        Check(session.Entities().Find(8, actor) && !actor.sleeping,
              "WakeUp ends both tracked sources of the remote player's sleeping presentation");

        animate.actionId = proto::AnimatePacketActionId::CriticalHit;
        animate.runtimeEntityId = 99;
        animate.data = 4.75f;
        Inject(session, animate);
        Check(session.TakeParticles().empty(), "Animate for an unknown runtime actor cannot emit particles");
        animate.runtimeEntityId = 8;
        Inject(session, animate);
        animate.runtimeEntityId = 7;
        animate.actionId = proto::AnimatePacketActionId::MagicCriticalHit;
        animate.data = 3.0f;
        Inject(session, animate);
        const auto particles = session.TakeParticles();
        Check(particles.size() == 2 && particles.front().name == "minecraft:critical_hit_emitter" &&
                  particles.front().molang == "{\"variable.particle_count\":4}" &&
                  particles.back().name == "minecraft:magic_critical_hit_emitter" &&
                  particles.back().molang == "{\"variable.particle_count\":3}" && particles.back().x == 1,
              "critical effects distinguish actions, integer particle counts and the local actor");

        std::vector<proto::AnimatePacket> swings;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            if (id != proto::AnimatePacket::kId)
                return;
            net::ReadStream stream(bytes.data(), bytes.size());
            proto::AnimatePacket swing;
            if (proto::Read(stream, swing))
                swings.push_back(std::move(swing));
        });
        Check(session.SendSwingArm("mine"), "an active actor sends its initial swing");
        for (int age = 0; age < 3; ++age) {
            Check(session.SendPlayerAuthInput(), "the local simulation advances an input tick");
            Check(!session.SendSwingArm("mine"), "the active swing suppresses retriggering before halfway");
        }
        Check(session.SendPlayerAuthInput() && session.SendSwingArm("attack"),
              "the local actor can swing again at half its base duration");
        Check(swings.size() == 2 && swings.front().runtimeEntityId == 7 && swings.front().hand == 0 &&
                  swings.front().data == 0 && swings.front().swingSource == "mine" &&
                  swings.back().swingSource == "attack",
              "outgoing animations use the local runtime ID, hand and original cause");
        session.SetSentTap({});

        session.BeginReplayMode("animate-before-player", 0, kBedrockProtocol);
        Check(!session.SendSwingArm("attack"), "local swing submission requires an active actor");
    }

    struct InventoryRig {
        perlin::BedrockSession session;
        std::vector<perlin::proto::ItemStackRequest> requests;
        std::vector<size_t> batchSizes;

        explicit InventoryRig(int protocol = perlin::kBedrockProtocol) {
            using namespace perlin;
            session.BeginReplayMode("inventory", 7, protocol);
            session.SetSentTap([this](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id != proto::ItemStackRequestPacket::kId)
                    return;
                proto::ItemStackRequestPacket packet;
                net::ReadStream stream(bytes.data(), bytes.size());
                Check(proto::Read(stream, packet) && stream.remaining() == 0, "inventory request encodes fully");
                batchSizes.push_back(packet.requests.size());
                for (const auto& request : packet.requests)
                    requests.push_back(request);
            });
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry item;
            item.name = "minecraft:arrow";
            item.runtimeId = 5;
            registry.itemstates.push_back(item);
            item.name = "minecraft:saddle";
            item.runtimeId = 6;
            registry.itemstates.push_back(item);
            Inject(session, registry);
        }

        ~InventoryRig() { session.SetSentTap({}); }

        void Open(perlin::proto::WindowType type) {
            perlin::proto::ContainerOpenPacket packet;
            packet.windowId = static_cast<perlin::proto::WindowID>(1);
            packet.windowType = type;
            if (type == perlin::proto::WindowType::Horse) {
                perlin::proto::AddEntityPacket horse;
                horse.runtimeId = 2;
                horse.uniqueId = 12;
                horse.entityType = "minecraft:horse";
                Inject(session, horse);
                packet.runtimeEntityId = horse.uniqueId;
            }
            Inject(session, packet);
        }

        void Store(int window, perlin::proto::ContainerSlotType type, int slot, int count, int stackId) {
            using namespace perlin::proto;
            InventorySlotPacket packet;
            packet.windowId = static_cast<WindowIDVarint>(window);
            packet.container = FullContainerName{};
            packet.container->containerId = type;
            packet.slot = slot;
            packet.item.networkId = type == ContainerSlotType::HorseEquip && slot == 0 ? 6 : 5;
            packet.item.count = static_cast<uint16_t>(count);
            packet.item.hasStackId = true;
            packet.item.stackId = stackId;
            packet.item.extra = ItemExtraDataWithoutBlockingTick{};
            Inject(session, packet);
        }

        void RespondToPending(perlin::proto::ContainerSlotType type, int slot, int count, int stackId) {
            Store(0, perlin::proto::ContainerSlotType::HotbarAndInventory, 8, 1, 90);
            const size_t before = requests.size();
            session.InvHotbarKey(8, 7);
            session.InvPump();
            if (requests.size() != before + 1) {
                Check(false, "inventory response fixture creates a pending request");
                return;
            }
            const auto requestId = requests.back().requestId;
            requests.pop_back();
            Respond(type, slot, count, stackId, requestId);
        }

        void Respond(perlin::proto::ContainerSlotType type, int slot, int count, int stackId,
                     int32_t requestId) {
            using namespace perlin::proto;
            ItemStackResponsePacket packet;
            ItemStackResponsesEntry response;
            response.status = ItemStackResponsesEntryStatus::Ok;
            response.requestId = requestId;
            response.containers.emplace();
            ItemStackResponsesEntryContainersEntry container;
            container.slotType.containerId = type;
            ItemStackResponsesEntryContainersEntrySlotsEntry entry;
            entry.slot = static_cast<uint8_t>(slot);
            entry.hotbarSlot = static_cast<uint8_t>(slot);
            entry.count = static_cast<uint8_t>(count);
            if (count > 0)
                entry.itemStackId = stackId;
            container.slots.push_back(entry);
            response.containers->push_back(container);
            packet.responses.push_back(response);
            Inject(session, packet);
        }
    };
}

namespace perlin::selftest {
int HandlerDispatch() {
    ServerHandshakeAdmission();
    UpdateEquipmentInventory();
    LiveAttributeLimits();
    AddPlayerSpawn();
    PlayerSkinUpdate();
    RemoveActorRiders();
    MoveActorDelta();
    {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Store(0, C::HotbarAndInventory, 0, 4, 20);
        rig.session.InvClick(0, false);
        rig.session.InvClick(1, false);
        const auto predicted = rig.session.GetInventory();
        Check(predicted.hotbar[0].Empty() && predicted.hotbar[1].count == 4 && rig.batchSizes.empty(),
              "ItemStackRequest predicts each inventory operation immediately and waits for the flush");
        rig.Respond(C::HotbarAndInventory, 1, 1, 31, -5);
        Check(rig.session.GetInventory().hotbar[1].count == 4 && rig.batchSizes.empty(),
              "an acknowledgment cannot alter a request that has not been sent");
        rig.session.InvPump();
        Check(rig.batchSizes == std::vector<size_t>{2} && rig.requests.size() == 2 &&
                  rig.requests[0].requestId == -3 && rig.requests[1].requestId == -5,
              "ItemStackRequest puts ordered requests with successive odd IDs in one tick batch");
        rig.session.InvPump();
        Check(rig.batchSizes == std::vector<size_t>{2}, "an empty inventory tick sends no ItemStackRequest");

        rig.session.InvClick(1, false);
        rig.session.BeginReplayMode("inventory-request-reset", 7, kBedrockProtocol);
        rig.session.InvPump();
        Check(rig.batchSizes == std::vector<size_t>{2},
              "a new world does not send queued inventory requests from the previous one");
    }
    AnimateActorActions();
    {
        BedrockSession session;
        session.BeginReplayMode("inventory-content", 0, kBedrockProtocol);
        proto::InventoryContentPacket content;
        proto::ItemV4 item;
        item.networkId = 5;
        item.count = 3;
        content.windowId = proto::WindowIDVarint::Inventory;
        content.input = {item};
        Inject(session, content);
        Check(session.GetInventory().hotbar[0].Empty(), "InventoryContent waits for a local player");

        session.BeginReplayMode("inventory-content", 7, kBedrockProtocol);
        content.windowId = static_cast<proto::WindowIDVarint>(4);
        Inject(session, content);
        Check(session.GetInventory().hotbar[0].Empty(), "an unopened window cannot populate the player hotbar");

        content.windowId = proto::WindowIDVarint::Armor;
        content.container = proto::FullContainerName{};
        content.container.containerId = proto::ContainerSlotType::Offhand;
        content.input = {{}, {}, {}, {}, item};
        Inject(session, content);
        Check(session.GetInventory().bodyArmor.count == 3 && session.GetInventory().offhand.Empty(),
              "armor content addresses the fifth body slot through its window despite the container hint");
        content.input.back() = {};
        Inject(session, content);
        Check(session.GetInventory().bodyArmor.Empty(), "an empty body stack clears the fifth armor slot");

        content.windowId = proto::WindowIDVarint::Ui;
        content.container.containerId = proto::ContainerSlotType::Cursor;
        content.input = {item};
        Inject(session, content);
        Check(session.GetInventory().cursor.Empty(), "a partial UI inventory snapshot is ignored");
        content.input.resize(57);
        Inject(session, content);
        Check(session.GetInventory().cursor.count == 3,
              "the full UI snapshot assigns the cursor from its fixed position");
    }
    {
        constexpr auto dragId = proto::ServerboundCursorItemDragPacket::kId;
        constexpr auto requestId = proto::ItemStackRequestPacket::kId;
        for (int protocol : {2193, kBedrockProtocol}) {
            InventoryRig rig(protocol);
            auto& session = rig.session;
            std::vector<std::pair<uint32_t, std::vector<uint8_t>>> sent;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id == dragId || id == requestId)
                    sent.emplace_back(id, body);
            });
            session.SetCursorItemDragging(true);
            Check(sent.empty(), "a cursor split drag requires a local world");

            proto::StartGamePacket start;
            start.runtimeEntityId = 7;
            start.playerPosition = {0, 64, 0};
            start.serverAuthoritativeInventory = true;
            Inject(session, start);
            rig.Store(static_cast<int>(proto::WindowIDVarint::Ui), proto::ContainerSlotType::Cursor, 0, 10, 20);
            session.InjectIncoming(dragId, {0});
            Check(sent.empty(), "incoming cursor drag markers have no client effect or reply");

            session.SetCursorItemDragging(true);
            session.SetCursorItemDragging(true);
            session.InvSpread({0, 1}, 1);
            session.SetCursorItemDragging(false);
            session.SetCursorItemDragging(false);
            if (protocol == kBedrockProtocol) {
                Check(sent.size() == 3 && sent[0].first == dragId && sent[0].second == std::vector<uint8_t>{0} &&
                          sent[1].first == requestId && sent[2].first == dragId &&
                          sent[2].second == std::vector<uint8_t>{1},
                      "an inventory spread sends its queued request between literal start and stop bytes");
                const size_t beforeClose = sent.size();
                session.SetCursorItemDragging(true);
                session.CloseInventory();
                Check(sent.size() >= beforeClose + 2 && sent[beforeClose].first == dragId &&
                          sent[beforeClose].second == std::vector<uint8_t>{0} && sent.back().first == dragId &&
                          sent.back().second == std::vector<uint8_t>{1},
                      "closing the inventory ends a pending cursor split drag");
            } else {
                session.InvPump();
                Check(sent.size() == 1 && sent[0].first == requestId,
                      "a profile without packet 358 sends only the existing inventory request");
            }
        }
    }
    {
        BedrockSession session;
        session.BeginReplayMode("player-list-before-world", 0, kBedrockProtocol);
        proto::PlayerListPacket list;
        proto::PlayerRecord record;
        record.type = proto::PlayerRecordType::Add;
        record.uuid.bytes[0] = 1;
        record.entityUniqueId = 18;
        record.username = "Roster peer";
        record.skinData.skinId = "peer-skin";
        record.skinData.skinData.width = 64;
        record.skinData.skinData.height = 32;
        record.skinData.skinData.data.assign(64 * 32 * 4, 255);
        list.records = {record};
        Inject(session, list);
        Check(session.PlayerList().empty(), "PlayerList requires the active local actor");

        session.BeginReplayMode("connection-name", 7, kBedrockProtocol);
        MovementProtocolTestAccess::SetUniqueId(session, 17);
        Inject(session, list);
        proto::AddPlayerPacket peer;
        peer.uuid = record.uuid;
        peer.runtimeId = 8;
        peer.uniqueId = record.entityUniqueId;
        peer.username = "Actor peer";
        Inject(session, peer);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.skin && actor.skin->skinId == "peer-skin",
              "a later actor spawn uses its cached roster skin");
        list.records.front().username = "Renamed peer";
        Inject(session, list);
        const auto entries = session.PlayerList();
        Check(entries.size() == 1 && entries.front().name == "Renamed peer" && entries.front().uid == 18,
              "a refreshed UUID updates its one roster entry");

        list.records.front().type = proto::PlayerRecordType::Remove;
        Inject(session, list);
        Check(session.PlayerList().empty() && session.Entities().Find(8, actor) && actor.skin &&
                  actor.skin->skinRgba.size() == 64 * 32 * 4,
              "PlayerList removal deletes the row and retains the active actor's skin");
        session.Entities().RemoveRuntime(peer.runtimeId);
        Inject(session, peer);
        Check(session.Entities().Find(8, actor) && !actor.skin,
              "the removed roster skin is unavailable to a replacement actor");

        record.uuid.bytes[0] = 2;
        record.entityUniqueId = 17;
        record.username = "Local server name";
        list.records = {record};
        Inject(session, list);
        Check(session.OwnActorName() == "Local server name" && session.PlayerName() == "connection-name",
              "the local roster entry updates the in-world actor name");
        session.BeginReplayMode("new-connection", 7, kBedrockProtocol);
        Check(session.OwnActorName() == "new-connection" && session.PlayerList().empty(),
              "a new connection clears previous roster state");
    }
    {
        BedrockSession session;
        unsigned sent = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++sent; });
        const std::vector<uint8_t> skeleton{0xC4, 0xAC, 0x88, 0x01};
        session.InjectIncoming(proto::SetLastHurtByPacket::kId, skeleton);
        Check(!session.GetVitals().lastHurtByType, "SetLastHurtBy waits for a local player");
        session.BeginReplayMode("last-hurt-by", 7, kBedrockProtocol);
        const auto before = session.GetVitals();
        const auto damageEvents = session.HurtCount();
        session.InjectIncoming(proto::SetLastHurtByPacket::kId, skeleton);
        Check(session.GetVitals().lastHurtByType == 1116962 &&
                  session.GetVitals().health == before.health && session.HurtCount() == damageEvents && sent == 0,
              "SetLastHurtBy remembers the attacker type without applying damage or sending a reply");
        session.InjectIncoming(proto::SetLastHurtByPacket::kId, {2});
        Check(session.GetVitals().lastHurtByType == 1, "SetLastHurtBy replaces the last attacker type");
        session.BeginReplayMode("last-hurt-by-reset", 7, kBedrockProtocol);
        Check(!session.GetVitals().lastHurtByType, "SetLastHurtBy state is reset for a fresh replay world");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("change-mob-property", 7, kBedrockProtocol);
        unsigned replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::AddEntityPacket mob;
        mob.runtimeId = 8;
        mob.uniqueId = 42;
        mob.entityType = "minecraft:pig";
        Inject(session, mob);
        session.Entities().SetProperty(8, "test:variant", 1.0f);
        session.Entities().SetPropertyText(8, "test:variant", "initial");

        proto::ChangeMobPropertyPacket change;
        change.entityUniqueId = 42;
        change.property = "test:variant";
        change.stringValue = "changed";
        Inject(session, change);
        change.stringValue.clear();
        change.floatValue = 2.0f;
        Inject(session, change);

        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.props == decltype(actor.props){{"test:variant", 1.0f}} &&
                  actor.propText == decltype(actor.propText){{"test:variant", "initial"}} && replies == 0,
              "retail ChangeMobProperty leaves synchronized mob properties unchanged and emits no reply");
        session.SetSentTap({});
    }
    {
        BedrockSession session;
        session.BeginReplayMode("actor-property-overrides", 0, kBedrockProtocol);
        constexpr uint32_t id = proto::PlayerUpdateEntityOverridesPacket::kId;
        const std::vector<uint8_t> enumOverride{0x53, 0, 2, 2, 1, 0, 0, 0};
        const std::vector<uint8_t> floatOverride{0x53, 1, 3, 3, 0, 0, 0x20, 0x40};
        session.InjectIncoming(id, enumOverride);
        proto::StartGamePacket start;
        start.entityId = 1;
        start.runtimeEntityId = 7;
        Inject(session, start);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });

        proto::SyncEntityPropertyPacket schema;
        auto& bytes = schema.nbt.bytes;
        auto nbtField = [&](uint8_t tag, const std::string& name) {
            bytes.push_back(tag);
            wire::WriteString(bytes, name);
        };
        nbtField(10, "");
        nbtField(8, "type");
        wire::WriteString(bytes, "minecraft:pig");
        nbtField(9, "properties");
        bytes.insert(bytes.end(), {10, 8}); // List of four compounds.
        nbtField(8, "name");
        wire::WriteString(bytes, "test:variant");
        nbtField(3, "type");
        const size_t enumType = bytes.size();
        bytes.push_back(6);
        nbtField(9, "enum");
        bytes.insert(bytes.end(), {8, 4});
        wire::WriteString(bytes, "base");
        wire::WriteString(bytes, "alternate");
        bytes.push_back(0);
        nbtField(8, "name");
        wire::WriteString(bytes, "test:size");
        nbtField(3, "type");
        bytes.push_back(2);
        const size_t minTag = bytes.size();
        nbtField(5, "min");
        const size_t minValue = bytes.size();
        bytes.insert(bytes.end(), {0, 0, 0, 0});
        nbtField(5, "max");
        bytes.insert(bytes.end(), {0, 0, 0x20, 0x41, 0});
        nbtField(8, "name");
        wire::WriteString(bytes, "test:count");
        nbtField(3, "type");
        bytes.push_back(0);
        nbtField(3, "min");
        bytes.push_back(4);
        nbtField(3, "max");
        bytes.insert(bytes.end(), {16, 0});
        nbtField(8, "name");
        wire::WriteString(bytes, "test:marked");
        nbtField(3, "type");
        bytes.insert(bytes.end(), {4, 0, 0});
        Inject(session, schema);

        auto invalidType = schema;
        invalidType.nbt.bytes[enumType] = 8; // An unrecognized property type, still an NBT Int.
        Inject(session, invalidType);
        auto invalidBound = schema;
        invalidBound.nbt.bytes[minTag] = 3;
        invalidBound.nbt.bytes.erase(invalidBound.nbt.bytes.begin() + minValue + 1,
                                     invalidBound.nbt.bytes.begin() + minValue + 4);
        Inject(session, invalidBound);

        session.InjectIncoming(id, floatOverride); // The actor has no runtime ID yet.
        proto::AddEntityPacket pig;
        pig.uniqueId = -42;
        pig.runtimeId = 8;
        pig.entityType = "minecraft:pig";
        pig.properties.ints = {{0, 0}};
        pig.properties.floats = {{1, 1.25f}};
        Inject(session, pig);
        entity::Entity actor;
        Check(session.Entities().Find(8, actor) && actor.propText["test:variant"] == "base" &&
                  actor.props["test:size"] == 2.5f,
              "entity overrides ignore pre-world packets, then follow the actor unique ID through spawn");

        pig.uniqueId = 8;
        pig.runtimeId = 9;
        Inject(session, pig);
        entity::Entity baseline;
        Check(session.Entities().Find(8, baseline) && baseline.props["test:size"] == 2.5f &&
                  baseline.propText["test:variant"] == "base" && replies == 0,
              "invalid schema replacements preserve the valid enum and float schema without a reply");
        session.InjectIncoming(id, enumOverride);
        entity::Entity unrelated;
        Check(session.Entities().FindUnique(-42, actor) && actor.propText["test:variant"] == "alternate" &&
                  session.Entities().FindUnique(8, unrelated) && unrelated.propText["test:variant"] == "base",
              "an enum override reaches only the actor with the matching signed unique ID");
        session.InjectIncoming(id, {0x53, 1, 3, 3, 0, 0, 0x80, 0x7f});
        Check(session.Entities().Find(8, actor) && actor.props["test:size"] == 2.5f,
              "a nonfinite float cannot overwrite an existing property override");

        proto::SetEntityDataPacket properties;
        properties.runtimeEntityId = 8;
        properties.properties.floats = {{1, 1.75f}};
        Inject(session, properties);
        session.InjectIncoming(id, {0x53, 0, 1, 1});
        Check(session.Entities().Find(8, actor) && actor.propText["test:variant"] == "base" &&
                  actor.props["test:size"] == 2.5f,
              "removing one property override restores its base value and preserves the others");
        session.InjectIncoming(id, {0x53, 1, 0, 0});
        Check(session.Entities().Find(8, actor) && actor.props["test:size"] == 1.75f && replies == 0,
              "clearing an actor reveals subsequent normal property updates and emits no acknowledgement");

        properties.runtimeEntityId = 9;
        properties.properties.ints = {{0, 1}, {2, 99}, {3, 1}};
        properties.properties.floats = {{1, -10.0f}};
        Inject(session, properties);
        Check(session.Entities().Find(9, actor) && actor.props["test:count"] == 8 && actor.props["test:size"] == 0 &&
                  actor.props["test:marked"] == 1 && actor.propText["test:variant"] == "alternate",
              "SetEntityData clamps numeric properties to the schema and applies a valid boolean and enum");
        properties.properties.ints = {{0, 2}, {1, 2}, {2, -5}, {3, 7}};
        properties.properties.floats = {{2, 4.0f}};
        Inject(session, properties);
        Check(session.Entities().Find(9, actor) && actor.props["test:count"] == 2 && actor.props["test:size"] == 0 &&
                  actor.props["test:marked"] == 1 && actor.props["test:variant"] == 1 &&
                  actor.propText["test:variant"] == "alternate" && replies == 0,
              "SetEntityData preserves values across mismatched types and invalid boolean and enum indices");
        session.SetSentTap({});
    }
    NetworkStackLatency();
    EquipmentHandSelection();
    AddItemEntitySpawn();
    AddActorSpawn();
    WorldTemplateUnlock();
    {
        BedrockSession session;
        session.BeginReplayMode("behavior-tree", 7, kBedrockProtocol);
        session.Entities().AddEntity(8, -8, "minecraft:cow", {3, 64, -9}, 0, 20, 20, 0, 1, 0, 0, 0);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        const std::vector<uint8_t> body{2, '{', '}'};
        proto::AddBehaviorTreePacket packet;
        net::ReadStream input(body.data(), body.size());
        Check(proto::Read(input, packet) && input.remaining() == 0 && packet.behaviortree == "{}",
              "AddBehaviorTree reads the literal descriptor string");
        session.InjectIncoming(proto::AddBehaviorTreePacket::kId, body);
        session.Entities().TickInterpolation();
        entity::Entity actor;
        Check(session.GetState() == BedrockSession::State::InGame && session.Entities().Find(8, actor) &&
                  actor.type == "minecraft:cow" && actor.pos == glm::dvec3(3, 64, -9) &&
                  session.TakeChat().empty() && session.TakeSounds().empty() && replies == 0,
              "retail AddBehaviorTree leaves the live actor alone and sends no reply");
        session.SetSentTap({});
    }
    {
        BedrockSession session;
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::SpawnParticleEffectPacket particle;
        particle.entityId = -1;
        particle.particleName = "minecraft:basic_flame_particle";
        particle.position = {1, 64, 3};
        particle.molangVariables = "{\"variable.alpha\":1}";
        Inject(session, particle);
        Check(session.TakeParticles().empty(), "particle effects require an active world");

        session.BeginReplayMode("particle-effect", 7, kBedrockProtocol);
        particle.dimension = 1;
        Inject(session, particle);
        Check(session.TakeParticles().empty(), "particle effects in a different dimension do not render");
        particle.dimension = 0;
        particle.entityId = 9;
        Inject(session, particle);
        Check(session.TakeParticles().empty(), "actor effects require the named actor's unique ID");

        session.Entities().AddEntity(99, 9, "minecraft:pig", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        Inject(session, particle);
        particle.entityId = -1;
        Inject(session, particle);
        const auto accepted = session.TakeParticles();
        Check(accepted.size() == 2 && accepted.front().name == particle.particleName &&
                  accepted.front().molang == *particle.molangVariables && accepted.back().x == 1 &&
                  accepted.back().y == 64 && accepted.back().z == 3 && replies == 0,
              "a valid actor or unattached effect is queued with its payload and no reply");
    }

    NetworkSettingsCompression();
    MotionPredictionHints();
    OnScreenTextureAnimation();
    TextureShift();
    PacketViolationWarning();
    AbilityLayers();
    {
        BedrockSession session;
        session.BeginReplayMode("set-player-game-type", 0, kBedrockProtocol);
        int sent = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++sent; });
        session.InjectIncoming(proto::SetPlayerGameTypePacket::kId, {0x02});
        Check(session.GameType() == 0 && !session.MayFly() && !session.Instabuild(),
              "SetPlayerGameType leaves gameplay untouched before a local player exists");

        session.BeginReplayMode("set-player-game-type", 7, kBedrockProtocol);
        session.InjectIncoming(proto::SetPlayerGameTypePacket::kId, {0x02});
        Check(session.GameType() == 1 && session.MayFly() && session.Instabuild(),
              "SetPlayerGameType changes the local player to creative");
        session.InjectIncoming(proto::SetPlayerGameTypePacket::kId, {0x02});
        Check(session.GameType() == 1 && session.MayFly() && session.Instabuild(),
              "repeating SetPlayerGameType keeps the effective mode and abilities");
        session.InjectIncoming(proto::SetPlayerGameTypePacket::kId, {0x00});
        Check(session.GameType() == 0 && !session.MayFly() && !session.Instabuild(),
              "SetPlayerGameType restores survival capabilities");
        Check(sent == 0, "SetPlayerGameType sends no immediate packet reply");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("commands-enabled", 0, kBedrockProtocol);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        session.InjectIncoming(proto::SetCommandsEnabledPacket::kId, {0});
        Check(!session.World().known && session.World().commandsEnabled && replies == 0,
              "command availability updates require a world");

        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.enableCommands = true;
        Inject(session, start);
        replies = 0;
        session.InjectIncoming(proto::SetCommandsEnabledPacket::kId, {0});
        Check(session.World().known && !session.World().commandsEnabled && replies == 0,
              "disabling commands updates world settings without a reply");
        session.InjectIncoming(proto::SetCommandsEnabledPacket::kId, {1});
        Check(session.World().commandsEnabled && replies == 0,
              "enabling commands replaces the previous world setting without a reply");
    }
    for (const int protocol : {2193, kBedrockProtocol}) {
        BedrockSession session;
        session.BeginReplayMode("resource-pack-chunks", 0, protocol);
        std::vector<proto::ResourcePackChunkRequestPacket> requests;
        bool decoded = true;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id == proto::ResourcePackChunkRequestPacket::kId) {
                net::ReadStream stream(body.data(), body.size());
                proto::ResourcePackChunkRequestPacket request;
                decoded &= proto::Read(stream, request) && stream.remaining() == 0;
                requests.push_back(std::move(request));
            }
        });

        proto::ResourcePacksInfoPacket offered;
        proto::TexturePackInfosEntry pack;
        pack.uuid.bytes[0] = 25;
        pack.version = "9.1.4";
        pack.size = 102;
        offered.texturePacks.push_back(pack);
        Inject(session, offered);
        proto::ResourcePackDataInfoPacket info;
        info.packId = PackDownloader::UuidString(pack.uuid) + "_" + pack.version;
        info.maxChunkSize = 1;
        info.chunkCount = 102;
        info.size = pack.size;
        Inject(session, info);

        constexpr size_t window = 100;
        bool sequential = requests.size() == window;
        for (size_t i = 0; i < requests.size(); ++i)
            sequential &= requests[i].packId == info.packId && requests[i].chunkIndex == i;
        Check(decoded && sequential, "the initial resource pack requests address chunks zero through 99");

        proto::ResourcePackChunkDataPacket first;
        first.packId = info.packId;
        first.payload = {0x2a};
        Inject(session, first);
        Check(decoded && requests.size() == window + 1 && requests.back().chunkIndex == window,
              "receiving a pack chunk refills the window with the next index");
    }
    PlayerAttributeLifecycle();
    {
        BedrockSession session;
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        session.BeginReplayMode("update-player-game-type", 0, kBedrockProtocol);
        constexpr auto update = proto::UpdatePlayerGameTypePacket::kId;
        // Creative, actor unique ID 11, no input tick.
        session.InjectIncoming(update, {2, 22, 0});
        Check(session.GameType() == 0 && !session.Instabuild(), "game type update before world state has no effect");
        session.BeginReplayMode("update-player-game-type", 7, kBedrockProtocol);
        session.InjectIncoming(update, {2, 22, 0});
        Check(session.GameType() == 0, "game type update never treats an unassigned local ID as a match");
        MovementProtocolTestAccess::SetUniqueId(session, 11);
        session.InjectIncoming(update, {2, 14, 0});
        Check(session.GameType() == 0, "matching the local runtime ID alone cannot change its game type");
        session.InjectIncoming(update, {2, 22, 0});
        Check(session.GameType() == 1 && session.MayFly() && session.Instabuild(),
              "an untimed update for the local unique ID immediately applies creative capabilities");
        session.InjectIncoming(update, {0, 22, 0});
        Check(session.GameType() == 0 && !session.MayFly() && !session.Instabuild() && replies == 0,
              "local survival is restored and neither update sends a reply");
    }

    {
        BedrockSession session;
        session.BeginReplayMode("pack-client-response", 0, kBedrockProtocol);
        std::vector<std::vector<uint8_t>> responses;
        const auto capture = [&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id == proto::ResourcePackClientResponsePacket::kId)
                responses.push_back(body);
        };
        session.SetSentTap(capture);
        proto::ResourcePacksInfoPacket offers;
        proto::TexturePackInfosEntry first;
        first.uuid.bytes[0] = 30;
        first.version = "1.7.3";
        first.size = 9;
        auto second = first;
        second.uuid.bytes[0] = 31;
        offers.texturePacks = {second, first, second};
        Inject(session, offers);
        std::vector<uint8_t> downloading{1};
        wire::WriteString(downloading, "downloading");
        downloading.push_back(2);
        wire::WriteString(downloading, PackDownloader::UuidString(first.uuid) + "_1.7.3");
        wire::WriteString(downloading, PackDownloader::UuidString(second.uuid) + "_1.7.3");
        Check(responses == std::vector<std::vector<uint8_t>>{downloading},
              "pack requests write a sorted set of UUID/version IDs");

        BedrockSession noDownload;
        noDownload.BeginReplayMode("pack-client-response-empty", 0, kBedrockProtocol);
        noDownload.SetSentTap(capture);
        Inject(noDownload, proto::ResourcePacksInfoPacket{});
        Inject(noDownload, proto::ResourcePackStackPacket{});
        std::vector<uint8_t> downloaded{2};
        wire::WriteString(downloaded, "downloadingfinished");
        std::vector<uint8_t> completed{3};
        wire::WriteString(completed, "resourcepackstackfinished");
        Check(responses == std::vector{downloading, downloaded, completed},
              "download and stack completion write the lowercase tag without a download list");
    }

    {
        BedrockSession session;
        session.BeginReplayMode("pack-offer-visuals", 0, kBedrockProtocol);
        Check(!session.VibrantVisualsDisabled(), "a new connection allows Vibrant Visuals");
        proto::ResourcePacksInfoPacket info;
        info.disableVibrantVisuals = true;
        Inject(session, info);
        Check(session.VibrantVisualsDisabled(), "the pack offer disables Vibrant Visuals for this server");
        info.disableVibrantVisuals = false;
        Inject(session, info);
        Check(!session.VibrantVisualsDisabled(), "a later offer can allow Vibrant Visuals again");
        info.disableVibrantVisuals = true;
        Inject(session, info);
        session.BeginReplayMode("next-pack-offer", 0, kBedrockProtocol);
        Check(!session.VibrantVisualsDisabled(), "the next connection starts with its own policy");
    }

    {
        BedrockSession session;
        session.BeginReplayMode("chat-boundary", 7, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::TextPacket message;
        message.category = proto::TextPacketCategory::Authored;
        message.type = proto::TextPacketType::Chat;
        message.sourceName = "Player";
        message.message.assign(512, 'a');
        Inject(session, message);
        Check(session.TakeChat().size() == 1, "chat accepts a 512-byte message");

        message.message.push_back('b');
        Inject(session, message);
        Check(session.TakeChat().empty(), "chat discards a message over 512 bytes");

        message.message = "short unfiltered text";
        message.hasFilteredMessage = true;
        message.filteredMessage = std::string(513, 'c');
        Inject(session, message);
        Check(session.TakeChat().empty(), "chat also checks the length of a supplied filtered message");

        message.type = proto::TextPacketType::Raw;
        message.category = proto::TextPacketCategory::MessageOnly;
        message.message.assign(513, 'd');
        message.hasFilteredMessage = false;
        message.filteredMessage.reset();
        Inject(session, message);
        Check(session.TakeChat().size() == 1 && replies == 0,
              "the chat limit leaves longer Raw text available and sends no reply");
    }

    {
        BedrockSession session;
        session.BeginReplayMode("pack-chunk-out-of-order", 0, kBedrockProtocol);
        std::vector<uint32_t> indices;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id != proto::ResourcePackChunkRequestPacket::kId)
                return;
            net::ReadStream stream(body.data(), body.size());
            proto::ResourcePackChunkRequestPacket request;
            if (proto::Read(stream, request) && stream.remaining() == 0)
                indices.push_back(request.chunkIndex);
        });
        proto::TexturePackInfosEntry pack;
        pack.uuid.bytes[0] = 29;
        pack.version = "1.3.1";
        pack.size = 102;
        proto::ResourcePacksInfoPacket offered;
        offered.texturePacks = {pack};
        Inject(session, offered);
        proto::ResourcePackDataInfoPacket info;
        info.packId = PackDownloader::UuidString(pack.uuid) + "_" + pack.version;
        info.maxChunkSize = 1;
        info.chunkCount = static_cast<uint32_t>(pack.size);
        info.size = pack.size;
        Inject(session, info);
        Check(indices.size() == 100 && session.PackProgress().bytes == 0,
              "chunk delivery fixture starts with the ordinary request window");

        proto::ResourcePackChunkDataPacket chunk;
        chunk.packId = info.packId;
        chunk.chunkIndex = 1;
        chunk.progress = 1;
        chunk.payload = {0x71};
        Inject(session, chunk);
        Check(indices.size() == 101 && indices.back() == 100 && session.PackProgress().bytes == 1,
              "an out-of-order chunk replenishes its request slot before the gap closes");
        Inject(session, chunk);
        Check(indices.size() == 101 && session.PackProgress().bytes == 1,
              "repeating a buffered chunk does not count the same delivery again");

        chunk.chunkIndex = 0;
        chunk.progress = 0;
        chunk.payload = {0x70};
        Inject(session, chunk);
        Check(indices.size() == 102 && indices.back() == 101 && session.PackProgress().bytes == 2,
              "the missing first chunk advances requests without recounting buffered bytes");
    }

    {
        BedrockSession session;
        session.BeginReplayMode("game-rules", 0, kBedrockProtocol);
        proto::GameRulesChangedPacket rules;
        proto::GameRuleI32 daylight;
        daylight.name = "DoDayLightCycle";
        daylight.type = proto::GameRuleI32Type::Bool;
        daylight.value = false;
        rules.rules = {daylight};
        Inject(session, rules);
        Check(!session.World().rules.contains("dodaylightcycle"),
              "GameRulesChanged ignores an update before the world exists");

        session.BeginReplayMode("game-rules", 7, kBedrockProtocol);
        SimClock::EnterVirtual();
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.currentTick = 800;
        Inject(session, start);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        SimClock::Advance(25);
        rules.rules[0].value = true;
        Inject(session, rules);
        double ticks = 0;
        Check(session.GetWorldTicks(ticks) && ticks == 800.5,
              "an unchanged daylight rule preserves the clock fraction");

        SimClock::Advance(25);
        rules.rules[0].value = false;
        Inject(session, rules);
        SimClock::Advance(100);
        Check(session.World().rules.at("dodaylightcycle") == 0 &&
                  session.GetWorldTicks(ticks) && ticks == 801,
              "GameRulesChanged applies case-insensitive daylight updates and pauses the clock");
        rules.rules[0].value = true;
        Inject(session, rules);
        SimClock::Advance(100);
        Check(session.GetWorldTicks(ticks) && ticks == 803 && replies == 0,
              "GameRulesChanged resumes the clock and produces no acknowledgement");
        SimClock::ExitVirtual();
    }

    {
        constexpr uint64_t overworld = 0x63d7ede73c38f916ULL;
        constexpr uint64_t custom = 7;
        constexpr uint64_t unknown = 9;
        constexpr auto packetId = proto::SyncWorldClocksPacket::kId;
        using Payload = proto::SyncWorldClocksPacketPayloadType;
        BedrockSession session;
        session.BeginReplayMode("world-clock-registry", 0, kBedrockProtocol);
        const auto& clocks = MovementProtocolTestAccess::WorldClocks(session);
        const std::vector<uint8_t> initializeCustom{
            1, 1, 7, 19, 'm', 'i', 'n', 'e', 'c', 'r', 'a', 'f', 't', ':',
            'o', 'v', 'e', 'r', 'w', 'o', 'r', 'l', 'd',
            0x0a, 1, 1, 0x80, 1, 1, 'm', 0x0e, 0,
        };
        session.InjectIncoming(packetId, initializeCustom);
        Check(clocks.empty(), "clock registry ignores packets before StartGame");

        SimClock::EnterVirtual();
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.currentTick = 800;
        Inject(session, start);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        double ticks = 0;
        Check(clocks.size() == 1 && clocks.at(overworld).markers.size() == 6,
              "StartGame installs the built-in Overworld clock and periodic markers");
        session.InjectIncoming(packetId, initializeCustom);
        Check(clocks.contains(custom) && clocks.at(custom).time == 5 && clocks.at(custom).paused &&
                  clocks.at(custom).markers.contains(128) &&
                  !clocks.at(custom).markers.at(128).period && session.GetWorldTicks(ticks) && ticks == 800,
              "registry initialization preserves exact clock IDs and nonperiodic markers");
        session.InjectIncoming(packetId, {0, 2, 7, 0x16, 0, 9, 0x18, 1});
        Check(clocks.at(custom).time == 11 && !clocks.at(custom).paused && !clocks.contains(unknown),
              "state synchronization only affects previously registered clocks");
        session.InjectIncoming(packetId, {2, 7, 1, 0x80, 1, 1, 'n', 0x12, 1, 0xc0, 0x5d, 0, 0});
        session.InjectIncoming(packetId, {2, 9, 1, 0x80, 1, 1, 'n', 0x12, 1, 0xc0, 0x5d, 0, 0});
        Check(clocks.at(custom).markers.size() == 1 && clocks.at(custom).markers.at(128).name == "n" &&
                  clocks.at(custom).markers.at(128).time == 9 && clocks.at(custom).markers.at(128).period == 24000 &&
                  !clocks.contains(unknown),
              "marker addition replaces the same ID on a known clock and preserves the optional period");
        session.InjectIncoming(packetId, {3, 7, 2, 0x80, 1, 8});
        Check(clocks.at(custom).markers.empty(), "marker removal ignores unknown IDs and erases the named ID");

        proto::SyncWorldClocksPacket packet;
        packet.payloadType = Payload::SyncState;
        packet.syncStates = {{overworld, 100, false}};
        Inject(session, packet);
        SimClock::Advance(25);
        Inject(session, packet);
        Check(session.GetWorldTicks(ticks) && ticks == 100.5, "an unchanged clock update keeps elapsed time");
        packet.syncStates[0].paused = true;
        Inject(session, packet);
        SimClock::Advance(100);
        Check(session.GetWorldTicks(ticks) && ticks == 100, "a clock pause applies even when its time is unchanged");

        packet = {};
        packet.payloadType = Payload::InitializeRegistry;
        packet.clocks = {{overworld, "minecraft:overworld", -1, true, {}}};
        Inject(session, packet);
        int64_t day = 0;
        int tickOfDay = 0;
        Check(clocks.contains(custom) && clocks.at(overworld).markers.empty() &&
                  session.GetWorldTime(day, tickOfDay) && day == -1 && tickOfDay == 23999,
              "reinitializing an existing clock replaces that clock and accepts signed time");
        Check(replies == 0, "clock packets send no reply");
        session.SetSentTap({});
        session.BeginReplayMode("new-clock-registry", 0, kBedrockProtocol);
        Check(clocks.empty() && !session.GetWorldTicks(ticks), "a new world discards the previous clock registry");
        SimClock::ExitVirtual();
    }

    {
        BedrockSession session;
        session.BeginReplayMode("transfer-reload", 7, kBedrockProtocol);
        session.SetPose(10, 70, -8, 0, 0);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::TransferPacket reload;
        reload.serverAddress = "127.0.0.1";
        reload.port = 1;
        reload.reloadWorld = true;
        Inject(session, reload);
        session.Update();
        Check(!session.Transferring() && session.GetPose().known && session.GetPose().x == 10 && replies == 0,
              "a Transfer world reload does not reconnect to the packet's address or send a reply");
    }

    {
        BedrockSession session;
        session.BeginReplayMode("add-painting", 0, kBedrockProtocol);
        proto::AddPaintingPacket painting;
        painting.entityIdSelf = 100;
        painting.runtimeEntityId = 21;
        painting.coordinates = {2.5f, 64.5f, -3.5f};
        painting.direction = 0;
        painting.title = "kebab";
        entity::Entity actor;
        Inject(session, painting);
        Check(!session.Entities().Find(21, actor), "AddPainting requires a local player");

        session.BeginReplayMode("add-painting", 7, kBedrockProtocol);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        Inject(session, painting);
        Check(session.Entities().Find(21, actor) && actor.uniqueId == 100 && actor.type == "minecraft:painting" &&
                  actor.pos == glm::dvec3(2.5, 64.5, -3.5) && actor.yaw == 180 && actor.headYaw == 180 &&
                  actor.propText["painting_motive"] == "kebab",
              "AddPainting installs the motive, position and native south-facing orientation");

        painting.runtimeEntityId = 22;
        painting.direction = 2;
        painting.title = "aztec";
        Inject(session, painting);
        Check(!session.Entities().Find(21, actor) && session.Entities().FindUnique(100, actor) &&
                  actor.runtimeId == 22 && actor.yaw == 0 && actor.headYaw == 0 &&
                  actor.propText["painting_motive"] == "aztec",
              "AddPainting replaces the old unique actor and applies the north-facing orientation");
        Check(replies == 0, "AddPainting sends no packet reply");
    }

    {
        const std::array<std::pair<uint8_t, int>, 6> failures{
            {{4, 47}, {5, 132}, {6, 131}, {7, 25}, {8, 133}, {9, 134}}
        };
        for (const auto& [status, reason] : failures) {
            BedrockSession session;
            int replies = 0;
            session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            session.InjectIncoming(proto::PlayStatusPacket::kId, {0, 0, 0, status});
            const auto disconnect = session.GetDisconnectInfo();
            Check(session.GetState() == BedrockSession::State::Failed && disconnect.happened &&
                      disconnect.reason == reason && !disconnect.message.empty() &&
                      !disconnect.connectionLost && replies == 0,
                  "an explicit PlayStatus failure presents its corresponding reason without a reply");
        }
    }
    {
        BedrockSession session;
        session.BeginReplayMode("block-pick", 7, kBedrockProtocol);
        session.SelectHotbarSlot(3);
        std::vector<std::vector<uint8_t>> requests;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id == proto::BlockPickRequestPacket::kId)
                requests.push_back(body);
        });
        Check(session.SendPickBlock(-4, -16, 20) && session.SendPickBlock(-4, -16, 20, true) &&
                  requests == std::vector<std::vector<uint8_t>>{{7, 31, 40, 0, 9}, {7, 31, 40, 1, 9}},
              "block pick writes signed block coordinates, data flag and nine max slots");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("granted-chunk-radius", 0, kBedrockProtocol);
        session.SetChunkRadius(16);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        session.InjectIncoming(proto::ChunkRadiusUpdatePacket::kId, {14});
        Check(session.GrantedRadius() == 0 && replies == 0,
              "granted chunk radius needs a local player");
        session.BeginReplayMode("granted-chunk-radius", 7, kBedrockProtocol);
        session.InjectIncoming(proto::ChunkRadiusUpdatePacket::kId, {14});
        Check(session.GrantedRadius() == 7 && session.RequestedRadius() == 16 && replies == 0,
              "a server radius updates the granted limit without changing the request or replying");
        session.InjectIncoming(proto::ChunkRadiusUpdatePacket::kId, {24});
        Check(session.GrantedRadius() == 12 && replies == 0,
              "a subsequent granted radius replaces the previous one");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("set-time", 7, kBedrockProtocol);
        SimClock::EnterVirtual();
        proto::SetTimePacket time;
        time.time = 5000;
        Inject(session, time);
        time.time = 6000;
        Inject(session, time);
        SimClock::Advance(250);
        double ticks = 0.0;
        Check(!session.GetWorldTicks(ticks), "time is pending before StartGame");

        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.currentTick = 123;
        Inject(session, start);
        Check(session.GetWorldTicks(ticks) && ticks == 6000,
              "the world starts with the latest SetTime and no pre-world advance");
        SimClock::Advance(250);
        Check(session.GetWorldTicks(ticks) && ticks == 6005, "the started world advances its time");

        time.time = 12000;
        Inject(session, time);
        Check(session.GetWorldTicks(ticks) && ticks == 12000, "SetTime updates a running world");
        session.BeginReplayMode("set-time-next-world", 7, kBedrockProtocol);
        Check(!session.GetWorldTicks(ticks), "a new world does not reuse the previous clock");
        SimClock::ExitVirtual();
    }
    {
        BedrockSession session;
        session.BeginReplayMode("experience-orb", 7, kBedrockProtocol);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::SpawnExperienceOrbPacket orb;
        orb.position = {1, 64, 3};
        orb.count = 5;
        Inject(session, orb);
        Check(session.Entities().Snapshot().empty() && session.TakeParticles().empty() &&
                  session.TakeSounds().empty() && replies == 0,
              "standalone experience-orb packet has no actor, particle, sound or reply");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("difficulty", 0, kBedrockProtocol);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        session.InjectIncoming(proto::SetDifficultyPacket::kId, {3});
        Check(!session.World().known && session.World().difficulty == 2 && replies == 0,
              "difficulty updates require a world");

        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.difficulty = 1;
        Inject(session, start);
        Check(session.World().known && session.World().difficulty == 1,
              "difficulty starts with the StartGame value");
        replies = 0;
        session.InjectIncoming(proto::SetDifficultyPacket::kId, {3});
        session.InjectIncoming(proto::SetDifficultyPacket::kId, {3});
        Check(session.World().difficulty == 3 && replies == 0,
              "difficulty changes are applied without an acknowledgment and repeats are idempotent");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("spawn-position", 0, kBedrockProtocol);
        proto::SetSpawnPositionPacket spawn;
        spawn.spawnType = proto::SetSpawnPositionPacketSpawnType::World;
        spawn.playerPosition = {-12, -32, 42};
        spawn.worldPosition = {0, 80, 0};
        Inject(session, spawn);
        Check(!session.HaveWorldSpawn(), "world spawn requires a local player");

        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.spawnPosition = {4, 70, 6};
        Inject(session, start);
        int target[3];
        session.GetWorldSpawn(target);
        Check(session.HaveWorldSpawn() && target[0] == 4 && target[1] == 70 && target[2] == 6,
              "the compass starts with the world's initial spawn");

        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        Inject(session, spawn);
        session.GetWorldSpawn(target);
        Check(session.HaveWorldSpawn() && target[0] == -12 && target[1] == -32 && target[2] == 42,
              "world spawn uses the first block position, including its signed height");

        spawn.spawnType = proto::SetSpawnPositionPacketSpawnType::Player;
        spawn.playerPosition = {300, 64, 400};
        Inject(session, spawn);
        session.GetWorldSpawn(target);
        Check(target[0] == -12 && target[1] == -32 && target[2] == 42 && replies == 0,
              "personal respawn does not change the compass target or cause a reply");

        session.BeginReplayMode("new-spawn-position", 7, kBedrockProtocol);
        Check(!session.HaveWorldSpawn(), "a new world clears its previous compass target");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("actor-pick", 7, kBedrockProtocol);
        session.SelectHotbarSlot(3);
        std::vector<std::vector<uint8_t>> requests;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id == proto::EntityPickRequestPacket::kId)
                requests.push_back(body);
        });
        entity::Entity target;
        target.runtimeId = 5;
        target.uniqueId = 0x13579bdf2468ace0;
        Check(session.SendPickEntity(target) && session.SendPickEntity(target, true) &&
                  requests == std::vector<std::vector<uint8_t>>{
                      {0xe0, 0xac, 0x68, 0x24, 0xdf, 0x9b, 0x57, 0x13, 9, 0},
                      {0xe0, 0xac, 0x68, 0x24, 0xdf, 0x9b, 0x57, 0x13, 9, 1}},
              "actor pick writes the unique ID, nine max slots and the requested data flag");
    }
    for (int protocol : {944, 2193, kBedrockProtocol}) {
        using C = proto::ContainerSlotType;
        InventoryRig rig(protocol);
        rig.Store(0, C::HotbarAndInventory, 0, 5, 13);
        rig.Store(119, C::Offhand, 0, 7, 26);
        proto::MobEquipmentPacket equipment;
        equipment.runtimeEntityId = 7;
        equipment.windowId = proto::WindowID::Inventory;
        equipment.slot = 0;
        equipment.selectedSlot = 2;
        equipment.item.networkId = 6;
        equipment.item.count = 1;
        equipment.item.hasStackId = true;
        equipment.item.stackId = 77;
        equipment.item.extra = proto::ItemExtraDataWithoutBlockingTick{};
        Inject(rig.session, equipment);
        Check(rig.session.GetInventory().selected == 2 &&
                  rig.session.GetInventory().hotbar[0].name == "minecraft:arrow" &&
                  rig.session.GetInventory().hotbar[0].count == 5,
              "equipment: local Inventory update selects the slot without replacing item contents");
        equipment.windowId = static_cast<proto::WindowID>(119);
        equipment.selectedSlot = 4;
        Inject(rig.session, equipment);
        Check(rig.session.GetInventory().selected == 2 &&
                  rig.session.GetInventory().hotbar[0].count == 5 &&
                  rig.session.GetInventory().offhand.count == 7,
              "equipment: local offhand equipment packet changes neither selection nor either hand");
        equipment.windowId = static_cast<proto::WindowID>(1);
        Inject(rig.session, equipment);
        Check(rig.session.GetInventory().selected == 2,
              "equipment: other local equipment containers do not select the hotbar");
        equipment.windowId = proto::WindowID::Inventory;
        for (uint8_t slot : {uint8_t{9}, uint8_t{255}}) {
            equipment.selectedSlot = slot;
            Inject(rig.session, equipment);
            Check(rig.session.GetInventory().selected == 2,
                  "equipment: invalid selected slot is ignored instead of clamped");
        }
        equipment.runtimeEntityId = 8;
        equipment.selectedSlot = 3;
        Inject(rig.session, equipment);
        Check(rig.session.GetInventory().selected == 2,
              "equipment: another actor cannot change local selection");
        for (int32_t request : {0, 1, 2, -2, -4}) {
            rig.Respond(C::HotbarAndInventory, 0, 1, 99, request);
            Check(rig.session.GetInventory().hotbar[0].count == 5 && rig.requests.empty(),
                  "inventory response: invalid and legacy IDs do not change ordinary inventory state");
        }
        rig.session.InvClick(0, false);
        rig.session.InvPump();
        Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                  rig.requests[0].actions[0].source.stackId == 13,
              "equipment: the next inventory request retains the authoritative slot's original stack ID");

        BedrockSession noPlayer;
        equipment.runtimeEntityId = 7;
        Inject(noPlayer, equipment);
        Check(noPlayer.GetInventory().selected == 0,
              "equipment: no local player means no local selection mutation");

        size_t hotbarReplies = 0;
        rig.session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++hotbarReplies; });
        proto::PlayerHotbarPacket hotbar;
        hotbar.selectedSlot = 6;
        hotbar.windowId = static_cast<proto::WindowID>(119);
        hotbar.selectSlot = true;
        Inject(rig.session, hotbar);
        Check(rig.session.GetInventory().selected == 2,
              "hotbar: a non-inventory window cannot change the selected slot");
        hotbar.windowId = proto::WindowID::Inventory;
        Inject(rig.session, hotbar);
        Check(rig.session.GetInventory().selected == 6,
              "hotbar: the inventory window can change the selected slot");
        for (uint32_t slot : {9u, 255u, 0xffffffffu}) {
            hotbar.selectedSlot = slot;
            Inject(rig.session, hotbar);
            Check(rig.session.GetInventory().selected == 6,
                  "hotbar: invalid unsigned selected slots are ignored instead of clamped");
        }
        hotbar.selectedSlot = 1;
        hotbar.selectSlot = false;
        Inject(rig.session, hotbar);
        Check(rig.session.GetInventory().selected == 6,
              "hotbar: a packet without shouldSelectSlot cannot change selection");
        hotbar.selectSlot = true;
        Inject(noPlayer, hotbar);
        Check(noPlayer.GetInventory().selected == 0,
              "hotbar: no local player means no selection mutation");
        Check(hotbarReplies == 0, "PlayerHotbar sends no immediate reply");
    }
    {
        perlin::proto::MetadataDictionaryEntry e;
        e.value.emplace<1>(7);
        double d = 0;
        Check(perlin::handlers::MetaNumber(e, d) && d == 7.0, "MetaNumber reads integer metadata");
        Check(perlin::handlers::SaneWorldPos(1, 2, 3), "sane position accepted");
        Check(!perlin::handlers::SaneWorldPos(1e9f, 0, 0), "huge position rejected");
        Check(!perlin::handlers::SaneWorldPos(0, std::nanf(""), 0), "nan rejected");
        perlin::proto::MovePlayerPacket move;
        move.position = {200000, 20000, -200000};
        Check(perlin::handlers::SanePlayerMove(move),
              "MovePlayer accepts positions beyond the former local limits");
        move.position.x = 33554432.0f;
        Check(!perlin::handlers::SanePlayerMove(move), "MovePlayer position limit is exclusive");
        move.position.x = 0;
        move.headYaw = 33554432.0f;
        Check(perlin::handlers::SanePlayerMove(move), "MovePlayer head yaw limit is inclusive");
        move.headYaw = std::nextafter(move.headYaw, std::numeric_limits<float>::infinity());
        Check(!perlin::handlers::SanePlayerMove(move), "MovePlayer head yaw over the limit is rejected");
        Check(perlin::handlers::EqualsIgnoreCase("AbC", "aBc"), "case-insensitive equal");
        Check(!perlin::handlers::EqualsIgnoreCase("abc", "abd"), "different strings unequal");
        Check(!perlin::handlers::EqualsIgnoreCase("ab", "abc"), "different lengths unequal");
        perlin::proto::Uuid u{};
        u.bytes[0] = 0xab;
        u.bytes[15] = 0x01;
        const std::string key = perlin::handlers::UuidKey(u);
        Check(key.size() == 32 && key.substr(0, 2) == "ab" && key.substr(30) == "01", "uuid key format");
    }
    {
        perlin::BedrockSession session;
        Check(session.World().difficulty == 2, "difficulty default");
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.difficulty = 2;
        Inject(session, start);
        perlin::proto::SetDifficultyPacket diff;
        diff.difficulty = 3;
        Inject(session, diff);
        Check(session.World().difficulty == 3, "level handler: set_difficulty applied");



        session.InjectIncoming(perlin::proto::SetDifficultyPacket::kId, {});
        Check(session.World().difficulty == 3, "truncated packet leaves state unchanged");
        session.InjectIncoming(0x7fffffff, {1, 2, 3});
        Check(session.World().difficulty == 3, "unknown packet id ignored");

        perlin::proto::SetDifficultyPacket again;
        again.difficulty = 0;
        Inject(session, again);
        Check(session.World().difficulty == 0, "later packet supersedes earlier state");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("default-game-type-prejoin", 0, 2225);
        const proto::SetDefaultGameTypePacket creative{proto::GameMode::Creative};
        const proto::SetDefaultGameTypePacket survival{proto::GameMode::Survival};
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        Inject(session, creative);
        Check(session.World().worldGameMode == 0 && !session.MayFly(),
              "default game type: no update before a local player is available");

        session.BeginReplayMode("default-game-type", 7, 2225);
        Inject(session, proto::SetPlayerGameTypePacket{proto::GameMode::Fallback});
        Inject(session, creative);
        Check(session.GameType() == 5 && session.World().worldGameMode == 1 &&
                  session.MayFly() && session.Instabuild(),
              "default game type: creative immediately updates the fallback player's abilities");
        Inject(session, survival);
        Check(!session.MayFly() && !session.Instabuild(),
              "default game type: returning the fallback player to survival clears creative abilities");

        Inject(session, proto::SetPlayerGameTypePacket{proto::GameMode::Creative});
        Inject(session, survival);
        Check(session.GameType() == 1 && session.World().worldGameMode == 0 &&
                  session.MayFly() && session.Instabuild() && replies == 0,
              "default game type: preserves a player's explicit mode and sends no reply");
        session.SetSentTap({});
    }
    {
        perlin::BedrockSession session;
        session.BeginReplayMode("item-pickup", 80, perlin::kBedrockProtocol);
        session.Entities().AddItem(7, 70, {1, 2, 3}, "minecraft:stone", 1, 0, 0, false);
        perlin::proto::TakeItemEntityPacket take;
        take.runtimeEntityId = 7;
        take.target = 99;
        Inject(session, take);
        perlin::entity::Entity item;
        Check(session.TakeSounds().empty() && session.Entities().Find(7, item),
              "item pickup with an unknown collector leaves the item present and silent");

        session.Entities().AddEntity(99, 100, "minecraft:zombie", {1, 2, 4}, 0, 0, 0, 0, 1, 0, 0, 0);
        Inject(session, take);
        const auto sounds = session.TakeSounds();
        Check(sounds.size() == 1 && sounds[0].name == "pop" &&
                  sounds[0].kind == perlin::BedrockSession::SoundRequest::Kind::Named,
              "pickup by another collector pops");
        Check(sounds.size() == 1 && sounds[0].x == 1.0f && sounds[0].y == 2.0f && sounds[0].z == 3.0f,
              "pickup pop plays at the item");
        perlin::proto::RemoveEntityPacket remove;
        remove.entityIdSelf = 70;
        Inject(session, remove);
        Check(session.Entities().Find(7, item), "a collected item outlives its removal while it flies");

        session.Entities().AddItem(8, 71, {1, 2, 3}, "minecraft:stone", 1, 0, 0, false);
        take.runtimeEntityId = 8;
        take.target = 80;
        Inject(session, take);
        Check(session.TakeSounds().size() == 1, "the local collector is resolved without a remote actor");
        take.runtimeEntityId = 999;
        Inject(session, take);
        Check(session.TakeSounds().empty(), "a missing pickup actor produces no sound");
    }
    {
        perlin::BedrockSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        session.SetPose(1, 64, 3, 20, -5);
        perlin::proto::MovePlayerPacket head;
        head.runtimeId = 7;
        head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
        head.position = {200000, 20000, -200000};
        head.yaw = 120;
        head.pitch = 10;
        head.headYaw = 90;
        head.onGround = true;
        Inject(session, head);
        auto pose = session.GetPose();
        Check(pose.x == 1 && pose.y == 64 && pose.z == 3 && pose.yaw == 20,
              "OnlyHeadRot does not replace local position or body yaw");
        Check(pose.pitch == 10 && pose.headYaw == 90 && pose.onGround,
              "OnlyHeadRot applies local head rotation and ground state");
        perlin::BedrockSession::ServerMotion motion;
        Check(session.TakeServerMotion(motion) && motion.hasRotation && motion.yaw == 20 &&
                  motion.pitch == 10 && !motion.poseChanged && !motion.teleport && !motion.hasVelocity,
              "OnlyHeadRot updates local pitch without changing body yaw, position, or velocity");
        Check(!session.TakeServerMotion(motion), "OnlyHeadRot queues one rotation update");

        head.pitch = std::numeric_limits<float>::quiet_NaN();
        Inject(session, head);
        Check(session.GetPose().pitch == 10 && !session.TakeServerMotion(motion),
              "invalid local rotation leaves pose and motion queue unchanged");

        head.pitch = 15;
        head.mode = perlin::proto::MovePlayerPacketMode::Teleport;
        Inject(session, head);
        Check(session.GetPose().x == 1 && !session.TakeServerMotion(motion),
              "teleport mode without teleport data leaves the player unchanged");
        head.teleport = perlin::proto::MovePlayerPacketTeleport{};
        head.tick = 42;
        Inject(session, head);
        pose = session.GetPose();
        Check(pose.x == 200000 && pose.z == -200000 && pose.yaw == 120 && pose.pitch == 15,
              "teleport applies valid distant position and full rotation");
        Check(session.TakeServerMotion(motion) && motion.poseChanged && motion.teleport &&
                  motion.filterTravel && motion.hasVelocity && motion.tick == 42,
              "teleport still queues its existing simulation reset");
        head.position.x = movement::kPositionLimit;
        Inject(session, head);
        Check(session.GetPose().x == 200000 && !session.TakeServerMotion(motion),
              "out-of-range teleport cannot change pose or queue motion");
        session.SetPose(-200000, 20000, 200000, 30, 5);
        Check(session.GetPose().x == -200000 && session.GetPose().y == 20000,
              "local pose synchronization accepts valid distant coordinates");
        session.SetPose(movement::kPositionLimit, 64, 0, 30, 5);
        Check(session.GetPose().x == -200000, "out-of-range local pose is rejected");
    }
    {
        perlin::BedrockSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        perlin::proto::MovePlayerPacket head;
        head.runtimeId = 7;
        head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
        Inject(session, head);
        Check(!session.GetPose().known, "head rotation cannot manufacture an initial spawn position");
        session.Entities().AddPlayer(8, 80, "remote", "Remote", {5, 64, -7}, 0, 25, 25, 0, "");
        head.runtimeId = 8;
        head.position = {999, 500, 999};
        head.pitch = 15;
        head.yaw = 150;
        head.headYaw = 65;
        Inject(session, head);
        perlin::entity::Entity remote;
        Check(session.Entities().Find(8, remote) && remote.pos.x == 5 && remote.pos.y == 64 &&
                  remote.pos.z == -7 && remote.yaw == 25,
              "OnlyHeadRot does not move a remote player or replace its body yaw");
        Check(remote.pitch == 15 && remote.headYaw == 65,
              "OnlyHeadRot updates remote pitch and head yaw");
    }
    {
        perlin::BedrockSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        session.SetPose(1, 64, 3, 0, 0);
        perlin::proto::CorrectPlayerMovePredictionPacket correction;
        correction.predictionType = perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
        correction.position = {4, 65.62001f, 6};
        correction.delta = {0.1f, std::numeric_limits<float>::quiet_NaN(), 0};
        correction.tick = 12;
        Inject(session, correction);
        perlin::BedrockSession::ServerMotion motion;
        Check(session.GetPose().x == 1 && session.CorrectionCount() == 0 &&
                  !session.TakeServerMotion(motion),
              "non-finite correction velocity cannot poison local prediction state");
        correction.delta.y = -0.0784f;
        Inject(session, correction);
        Check(session.GetPose().x == 1 && session.CorrectionCount() == 1 &&
                  session.TakeServerMotion(motion) && motion.correction && motion.tick == 12 &&
                  motion.pos[0] == 4 && motion.velocity[1] == -0.0784f,
              "finite player correction queues position and velocity for tick replay");

        correction.predictionType = perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Vehicle;
        session.SetPredictedVehicle(8);
        correction.rotation = {0, 90};
        correction.angularVelocity = std::numeric_limits<float>::infinity();
        Inject(session, correction);
        perlin::BedrockSession::VehicleCorrection vehicle;
        Check(!session.TakeVehicleCorrection(vehicle), "non-finite vehicle angular velocity is rejected");
        correction.angularVelocity = 0.25f;
        Inject(session, correction);
        Check(session.TakeVehicleCorrection(vehicle) && vehicle.tick == 12 &&
                  vehicle.rotation[1] == 90 && vehicle.angularVelocity == 0.25f,
              "finite vehicle correction still reaches vehicle prediction");

        perlin::proto::SetEntityMotionPacket knockback;
        knockback.runtimeEntityId = 7;
        knockback.velocity = {std::numeric_limits<float>::infinity(), 0.4f, 0};
        knockback.tick = 13;
        Inject(session, knockback);
        Check(!session.TakeServerMotion(motion), "non-finite local entity motion is rejected");
        knockback.velocity.x = 0.2f;
        Inject(session, knockback);
        Check(session.TakeServerMotion(motion) && motion.stampedVelocity && motion.tick == 13 &&
                  motion.velocity[0] == 0.2f && motion.velocity[1] == 0.4f,
              "finite knockback retains its tick and velocity");
    }
    {
        using C = proto::ContainerSlotType;
        InventoryRig rig(2193);
        rig.Store(119, C::Offhand, 0, 3, 91);
        rig.RespondToPending(C::Armor, 4, 0, 0);
        rig.RespondToPending(C::Hotbar, BedrockSession::kInvOffhand, 0, 0);
        Check(rig.session.GetInventory().offhand.count == 3,
              "out-of-range armor and hotbar responses cannot clear the offhand slot");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("chunk-radius-request", 7, kBedrockProtocol);
        std::vector<std::vector<uint8_t>> requests;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id == proto::RequestChunkRadiusPacket::kId)
                requests.push_back(body);
        });
        session.SetChunkRadius(8);
        session.SetMaxViewDistance(3);
        session.RequestChunkRadiusNow();
        session.SetChunkRadius(4);
        session.SetMaxViewDistance(12);
        session.RequestChunkRadiusNow();
        session.SetChunkRadius(40);
        session.SetMaxViewDistance(100);
        session.RequestChunkRadiusNow();
        Check(requests == std::vector<std::vector<uint8_t>>{{16, 5}, {8, 12}, {80, 28}},
              "chunk radius request clamps the hardware capability independently of requested radius");
    }
    {
        InventoryRig rig;
        int replies = 0;
        rig.session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::ContainerSetDataPacket data;
        data.windowId = static_cast<proto::WindowID>(1);
        data.property = 0;
        data.value = 100;
        Inject(rig.session, data);
        Check(rig.session.WindowProperty(1, 0, -1) == -1,
              "ContainerSetData discards updates received before the window opens");

        rig.Open(proto::WindowType::Furnace);
        Check(rig.session.Furnace().cook == 0, "opening a furnace starts with fresh progress");
        data.windowId = static_cast<proto::WindowID>(2);
        Inject(rig.session, data);
        Check(rig.session.Furnace().cook == 0 && rig.session.WindowProperty(2, 0, -1) == -1,
              "ContainerSetData discards updates for another window");

        data.windowId = static_cast<proto::WindowID>(1);
        Inject(rig.session, data);
        data.property = 1;
        data.value = 20;
        Inject(rig.session, data);
        data.property = 2;
        data.value = 80;
        Inject(rig.session, data);
        Check(rig.session.Furnace().cook == .5f && rig.session.Furnace().burn == .25f,
              "the open furnace displays packet-driven cook and burn progress");
        Check(replies == 0, "ContainerSetData emits no packet reply");

        rig.session.CloseInventory();
        Check(rig.session.WindowProperty(1, 0, -1) == -1, "window data is cleared on close");
        rig.Open(proto::WindowType::Furnace);
        Check(rig.session.Furnace().cook == 0 && rig.session.Furnace().burn == 0,
              "reusing a window ID does not reuse the old furnace progress");
    }
    for (const auto type : {proto::WindowType::Furnace, proto::WindowType::BlastFurnace,
                            proto::WindowType::Smoker}) {
        using C = proto::ContainerSlotType;
        InventoryRig rig(2193);
        rig.Open(type);
        for (int slot = 0; slot < 3; ++slot)
            rig.Store(1, C::Container, slot, 4, 10 + slot);
        const C ingredient = type == proto::WindowType::BlastFurnace ? C::BlastFurnaceIngredient
                             : type == proto::WindowType::Smoker    ? C::SmokerIngredient
                                                                   : C::FurnaceIngredient;
        rig.RespondToPending(ingredient, 0, 1, 100);
        rig.RespondToPending(C::FurnaceFuel, 1, 2, 101);
        rig.RespondToPending(C::FurnaceOutput, 2, 3, 102);
        const auto view = rig.session.GetInventory();
        Check(view.chest[0].count == 1 && view.chest[1].count == 2 && view.chest[2].count == 3,
              "furnace ingredient, fuel and output responses update their own slots");
        rig.session.InvClick(BedrockSession::kInvChest0, false);
        rig.session.InvPump();
        Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                  rig.requests[0].actions[0].source.slotType.containerId == ingredient &&
                  rig.requests[0].actions[0].source.stackId == 100,
              "the next furnace action uses the server-confirmed stack ID");
    }
    {
        using C = proto::ContainerSlotType;
        InventoryRig rig(2193);
        rig.Open(proto::WindowType::Horse);
        rig.Store(1, C::HorseEquip, 0, 1, 31);
        rig.Store(1, C::Container, 0, 4, 32);
        rig.RespondToPending(C::HorseEquip, 0, 1, 71);
        rig.RespondToPending(C::Container, 0, 3, 72);
        const auto view = rig.session.GetInventory();
        Check(view.horse[0].count == 1 && view.horse[2].count == 3,
              "horse equipment and horse chest responses reach separate local slots");
        rig.session.InvClick(BedrockSession::kInvHorse0, false);
        rig.session.InvPump();
        Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                  rig.requests[0].actions[0].source.stackId == 71,
              "the next horse action uses the server-confirmed stack ID");
    }
    for (const int protocol : {2193, kBedrockProtocol}) {
        using C = proto::ContainerSlotType;
        InventoryRig rig(protocol);
        rig.Store(0, C::HotbarAndInventory, 0, 8, 13);
        rig.Respond(C::HotbarAndInventory, 0, 1, 99, -3);
        Check(rig.session.GetInventory().hotbar[0].count == 8,
              "inventory response: a valid-shaped request ID cannot change a slot before being sent");

        rig.session.InvClick(0, true);
        rig.session.InvPump();
        Check(rig.requests.size() == 1 && rig.session.GetInventory().hotbar[0].count == 4,
              "inventory response: splitting a stack creates a pending request");
        if (!rig.requests.empty()) {
            const auto id = rig.requests.front().requestId;
            rig.Respond(C::HotbarAndInventory, 0, 3, 71, id);
            Check(rig.session.GetInventory().hotbar[0].count == 3,
                  "inventory response: a matching request applies its slot update");
            rig.Respond(C::HotbarAndInventory, 0, 1, 72, id);
            Check(rig.session.GetInventory().hotbar[0].count == 3,
                  "inventory response: a duplicate response cannot apply an already retired request");
        }

        rig.session.InvClick(0, true);
        rig.session.InvPump();
        if (rig.requests.size() == 2) {
            const auto id = rig.requests.back().requestId;
            const auto predicted = rig.session.GetInventory().hotbar[0].count;
            rig.Respond(C::HotbarAndInventory, 0, 1, -1, id);
            Check(rig.session.GetInventory().hotbar[0].count == predicted,
                  "inventory response: a nonempty slot requires a positive server stack ID");
        } else {
            Check(false, "inventory response: a second pending request can be sent");
        }
    }
    {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(proto::WindowType::Horse);
        rig.Store(1, C::HorseEquip, 0, 1, 51);
        rig.session.InvClick(BedrockSession::kInvHorse0, false);
        rig.session.InvPump();
        Check(rig.requests.size() == 1 && rig.session.GetInventory().horse[0].Empty(),
              "taking horse equipment creates an optimistic request");
        if (!rig.requests.empty()) {
            proto::ItemStackResponsePacket reject;
            proto::ItemStackResponsesEntry response;
            response.status = proto::ItemStackResponsesEntryStatus::Error;
            response.requestId = rig.requests[0].requestId;
            reject.responses.push_back(response);
            Inject(rig.session, reject);
            Check(rig.session.GetInventory().horse[0].count == 1 && rig.session.GetInventory().cursor.Empty(),
                  "a rejected horse request restores the visible inventory");
            rig.session.InvClick(BedrockSession::kInvHorse0, false);
            rig.session.InvPump();
            Check(rig.requests.size() == 2 && rig.requests[1].actions.size() == 1 &&
                      rig.requests[1].actions[0].source.stackId == 51,
                  "a rejected horse request restores the raw item and stack ID for the next request");
        }
    }
    {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Store(0, C::HotbarAndInventory, 0, 1, 81);
        rig.session.previewOffhand = true;
        rig.session.SwapOffhand();
        rig.session.InvPump();
        Check(rig.session.GetInventory().offhand.count == 1 && rig.requests.size() == 1 &&
                  rig.requests[0].actions.size() == 1 &&
                  rig.requests[0].actions[0].typeId == proto::ItemStackRequestActionsEntryTypeId::Swap &&
                  rig.requests[0].actions[0].destination.slotType.containerId == C::Offhand,
              "offhand swap uses an inventory transaction even when preview offhand is enabled");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("cooldown", 7, kBedrockProtocol);
        std::vector<proto::TransactionUseItem> attempts;
        int cooldownEchoes = 0;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            if (id == proto::ClientStartItemCooldownPacket::kId)
                ++cooldownEchoes;
            if (id != proto::InventoryTransactionPacket::kId)
                return;
            proto::InventoryTransactionPacket packet;
            net::ReadStream stream(bytes.data(), bytes.size());
            Check(proto::Read(stream, packet) && stream.remaining() == 0, "cooldown transaction encodes fully");
            if (const auto* use = std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                attempts.push_back(*use);
        });
        proto::ItemRegistryPacket registry;
        proto::ItemstatesEntry horn;
        horn.name = "minecraft:goat_horn";
        horn.runtimeId = 21;
        horn.nbt = CooldownItem("unused", 0, "test:incorrect_override").nbt;
        registry.itemstates.push_back(horn);
        registry.itemstates.push_back(CooldownItem("test:first", 22, "test:shared"));
        registry.itemstates.push_back(CooldownItem("test:second", 23, "test:shared"));
        registry.itemstates.push_back(CooldownItem("test:attack", 24, "test:shared", "attack"));
        registry.itemstates.push_back(CooldownItem("minecraft:apple", 25, "food"));
        Inject(session, registry);

        Inject(session, proto::ClientStartItemCooldownPacket{"goat_horn", 3});
        Check(session.ItemCooldownTicks("minecraft:goat_horn") == 3 &&
                  session.ItemUseOnCooldown("minecraft:goat_horn"),
              "a native item getter's cooldown category takes precedence over component metadata");
        Inject(session, proto::ClientStartItemCooldownPacket{"minecraft:goat_horn", 1});
        Check(session.ItemCooldownTicks("minecraft:goat_horn") == 1,
              "qualified and unqualified categories replace the same cooldown");
        session.TickItemCooldowns();
        Check(!session.ItemUseOnCooldown("minecraft:goat_horn"), "cooldown expires after its simulation tick");
        Inject(session, proto::ClientStartItemCooldownPacket{"food", 2});
        Check(session.ItemUseOnCooldown("minecraft:apple"),
              "component cooldown metadata is read for vanilla item registry entries too");
        Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 2});
        Check(session.ItemUseOnCooldown("test:first") && session.ItemUseOnCooldown("test:second") &&
                  !session.ItemUseOnCooldown("test:attack") && session.ItemCooldownTicks("test:attack") == 2,
              "shared categories affect all members while use and attack actions stay distinct");
        session.InjectIncoming(proto::ClientStartItemCooldownPacket::kId, {0x04, 't'});
        Check(session.ItemCooldownTicks("test:first") == 2, "a truncated cooldown cannot reset valid state");
        Check(cooldownEchoes == 0, "received cooldowns are not echoed back to the server");

        proto::InventorySlotPacket held;
        held.windowId = proto::WindowIDVarint::Inventory;
        held.slot = 0;
        held.item.networkId = 22;
        held.item.count = 2;
        held.item.hasStackId = true;
        held.item.stackId = 9;
        Inject(session, held);
        Check(session.HeldItemUseOnCooldown(), "the selected main-hand item resolves its cooldown by network ID");
        proto::InventorySlotPacket offhand = held;
        offhand.windowId = proto::WindowIDVarint::Offhand;
        offhand.item.networkId = 21;
        Inject(session, offhand);
        session.SetUseOffhand(true);
        Check(!session.HeldItemUseOnCooldown(), "the off-hand query does not reuse the main-hand cooldown");
        session.SetUseOffhand(false);
        const float eye[3] = {0, 2, 0};
        Check(session.SendUseItemInAir(eye, true), "an air-use attempt is sent while the item is on cooldown");
        Check(attempts.size() == 1 &&
                  attempts.back().actionType == proto::TransactionUseItemActionType::ClickAir &&
                  attempts.back().clientCooldownState == proto::TransactionUseItemClientCooldownState::Off &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Failure,
              "ordinary air attempts preserve the matched client's cooldown and prediction wire states");
        Check(session.GetInventory().hotbar[0].count == 2, "a blocked air use does not consume inventory");
        held.item.blockRuntimeId = 1;
        Inject(session, held);
        session.NetLevel().EnsureChunk(0, 0);
        const int destination[3] = {0, 0, 0};
        const float click[3] = {0.5f, 0.5f, 0.5f};
        Check(!session.SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination),
              "a cooling-down held block does not produce a successful placement prediction");
        Check(attempts.size() == 2 &&
                  attempts.back().actionType == proto::TransactionUseItemActionType::ClickBlock &&
                  attempts.back().clientCooldownState == proto::TransactionUseItemClientCooldownState::Off &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Failure &&
                  session.GetInventory().hotbar[0].count == 2,
              "blocked placement still sends the failure transaction without consuming its item");
        Check(session.SendUseItemOnBlock(0, 0, 0, 1, click, eye, 1, destination) &&
                  attempts.size() == 3 &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Success,
              "a held-item cooldown does not block the block's own interaction");
        session.TickItemCooldowns();
        Check(session.ItemCooldownTicks("test:first") == 1, "one tick leaves one cooldown tick");
        session.TickItemCooldowns();
        Check(!session.ItemUseOnCooldown("test:first") && !session.ItemUseOnCooldown("test:second"),
              "all members of a category become usable when the cooldown expires");
        Check(session.SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination) &&
                  attempts.size() == 4 &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Success &&
                  session.GetInventory().hotbar[0].count == 1,
              "placement resumes and consumes one item after the server cooldown expires");
        Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 5});
        proto::ItemRegistryPacket replacement;
        replacement.itemstates.push_back(CooldownItem("test:first", 22, "test:changed"));
        Inject(session, replacement);
        Check(!session.ItemUseOnCooldown("test:first") && !session.ItemUseOnCooldown("test:second"),
              "registry replacement discards old item-to-category definitions");
        Inject(session, registry);
        Check(session.ItemCooldownTicks("test:first") == 5,
              "registry replacement preserves the player's active category durations");
        Inject(session, proto::ItemRegistryPacket{});
        Check(session.ItemCooldownTicks("test:first") == 5,
              "an ignored empty registry does not discard cooldown definitions");
        session.SetSentTap({});
    }
    {
        BedrockSession session;
        session.BeginReplayMode("debug-info", 7, kBedrockProtocol);
        session.SetPose(10, 64, -2, 90, 0);
        size_t replies = 0;
        session.SetSentTap([&](uint32_t, const auto&) { ++replies; });
        const std::vector<uint8_t> body{0x53, 4, 't', 'e', 's', 't'};
        proto::DebugInfoPacket packet;
        net::ReadStream input(body.data(), body.size());
        Check(proto::Read(input, packet) && input.remaining() == 0 && packet.playerUniqueId == -42 &&
                  packet.data == std::vector<uint8_t>{'t', 'e', 's', 't'},
              "retail DebugInfo fixture has both documented fields");
        session.InjectIncoming(proto::DebugInfoPacket::kId, body);
        session.Update();
        const auto pose = session.GetPose();
        Check(session.GetState() == BedrockSession::State::InGame &&
                  pose.x == 10 && pose.y == 64 && pose.z == -2 &&
                  session.TakeChat().empty() && session.TakeSounds().empty() &&
                  session.TakeParticles().empty() && replies == 0,
              "retail DebugInfo leaves the world, visible channels and connection unchanged");
    }
    for (bool hidden : {false, true}) {
        BedrockSession session;
        session.BeginReplayMode("disconnect-message", 7, kBedrockProtocol);
        int replies = 0;
        session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
        proto::DisconnectPacket disconnect;
        disconnect.reason = proto::DisconnectFailReason::Kicked;
        disconnect.hideDisconnectReason = hidden;
        disconnect.message = "Server is restarting";
        disconnect.filteredMessage = "Filtered restart message";
        Inject(session, disconnect);

        const auto info = session.GetDisconnectInfo();
        Check(session.GetState() == BedrockSession::State::Failed && info.happened &&
                  info.reason == static_cast<int>(disconnect.reason) && !info.connectionLost &&
                  info.message == (hidden ? "" : disconnect.message) && replies == 0,
              "server disconnect preserves its reason and the message allowed by the packet");
    }
    {
        BedrockSession session;
        session.BeginReplayMode("pack-data-info", 0, kBedrockProtocol);
        std::vector<std::vector<uint8_t>> requests;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id == proto::ResourcePackChunkRequestPacket::kId)
                requests.push_back(body);
        });
        proto::TexturePackInfosEntry pack;
        pack.uuid.bytes[0] = 28;
        pack.version = "2.3.1";
        pack.size = 5;
        proto::ResourcePacksInfoPacket offered;
        offered.texturePacks = {pack};
        Inject(session, offered);
        proto::ResourcePackDataInfoPacket info;
        info.packId = PackDownloader::UuidString(pack.uuid) + "_" + pack.version;
        info.maxChunkSize = 2;
        info.chunkCount = 1;
        info.size = pack.size;
        Inject(session, info);
        Check(requests == std::vector{
                              net::Encode(proto::ResourcePackChunkRequestPacket{.packId = info.packId, .chunkIndex = 0}),
                              net::Encode(proto::ResourcePackChunkRequestPacket{.packId = info.packId, .chunkIndex = 1}),
                              net::Encode(proto::ResourcePackChunkRequestPacket{.packId = info.packId, .chunkIndex = 2})},
              "ResourcePackDataInfo uses total bytes and maximum chunk size for the request range");
        Inject(session, info);
        Check(requests.size() == 3, "duplicate pack data-info does not restart a running download");
    }

    if (failures == 0)
        std::puts("handler_dispatch_test: ok");
    return failures == 0 ? 0 : 1;
}
}
