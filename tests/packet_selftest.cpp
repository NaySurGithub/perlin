#include "network/PacketDispatcher.hpp"
#include "network/Uuid.hpp"
#include "protocol/Packets.hpp"
#include "protocol/v944/Types.hpp"
#include "fixtures/protogen_switch_fixture.inc"

#include <cstdio>
#include <string>

namespace perlin::proto2225 {
    int RoundTripAll(std::string& failures, int& skipped);
}

using namespace perlin;
using namespace perlin::proto;

static_assert(FlagsMetadataFlags2::LayingDown == (uint64_t{1} << 0));
static_assert(FlagsMetadataFlags2::InScaffolding == (uint64_t{1} << 5));
static_assert(FlagsMetadataFlags2::OverScaffolding == (uint64_t{1} << 6));
static_assert(FlagsMetadataFlags2::FallThroughScaffolding == (uint64_t{1} << 7));
static_assert(FlagsMetadataFlags2::Sleeping == (uint64_t{1} << 12));
static_assert(FlagsMetadataFlags2::PushTowardsClosestSpace == (uint64_t{1} << 45));

static int failures = 0;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                          \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

template <class P> static bool Decode(const std::vector<uint8_t>& body, P& packet) {
    net::ReadStream stream(body.data(), body.size());
    return Read(stream, packet);
}

static void GameTestRequest() {
    const std::vector<uint8_t> bytes{0x0e, 0x06, 0x02, 0x01, 0x03, 0x7f, 0x0c, 0x08, 10,
                                     't', 'e', 's', 't', ':', 'b', 'a', 's', 'i', 'c'};
    for (int protocol : {944, 975, 1001, 2168, 2193, 2225}) {
        const net::context::ScopedSettings context({protocol, -1});
        GameTestRequestPacket packet;
        CHECK(Decode(bytes, packet));
        CHECK(packet.maxTestsPerBatch == 7);
        CHECK(packet.repetitions == 3);
        CHECK(static_cast<uint8_t>(packet.rotation) == 2);
        CHECK(packet.stopOnError);
        CHECK(packet.position.x == -2 && packet.position.y == -64 && packet.position.z == 6);
        CHECK(packet.testsPerRow == 4);
        CHECK(packet.name == "test:basic");
        CHECK(net::Encode(packet) == bytes);
    }
}

static void UpdateBlockSynced() {
    const std::vector<uint8_t> bytes{5,    0,    12,   0xac, 2,    2,    1,    0xfd, 0x80,
                                     0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 1,    2};
    for (int protocol : {944, 975, 1001, 2168, 2193, 2225}) {
        const net::context::ScopedSettings context({protocol, -1});
        UpdateBlockSyncedPacket packet;
        net::ReadStream input(bytes.data(), bytes.size());
        CHECK(Read(input, packet) && input.remaining() == 0);
        CHECK(packet.position.x == -3 && packet.position.y == 0 && packet.position.z == 6);
        CHECK(packet.blockRuntimeId == 300 && packet.flags == 2 && packet.layer == 1);
        CHECK(packet.entityUniqueId == UINT64_C(0x800000000000007d));
        CHECK(packet.transitionType == UpdateBlockSyncedPacketTransitionType::Destroy);
        CHECK(net::Encode(packet) == bytes);
    }
}

static void LegacyRequestSwitch() {
    using Legacy = proto944::TransactionLegacy;
    Legacy value;
    std::vector<uint8_t> encoded;
    CHECK(net::EncodeChecked(value, encoded));
    CHECK((encoded == std::vector<uint8_t>{0x00}));

    value.legacyTransactions.emplace();
    value.legacyTransactions->push_back({7, {{3}, {4}}});
    CHECK(net::EncodeChecked(value, encoded));
    CHECK((encoded == std::vector<uint8_t>{0x00}));
    const std::vector<uint8_t> zeroWithNextField{0x00, 0xA5};
    net::ReadStream zero(zeroWithNextField.data(), zeroWithNextField.size());
    CHECK(proto944::Read(zero, value) && zero.remaining() == 1 && *zero.position() == 0xA5);
    CHECK(value.legacyRequestId == 0 && !value.legacyTransactions);

    value.legacyRequestId = 1;
    value.legacyTransactions.reset();
    CHECK(!net::EncodeChecked(value, encoded));
    value.legacyTransactions.emplace();
    CHECK(net::EncodeChecked(value, encoded));
    CHECK((encoded == std::vector<uint8_t>{0x02, 0x00}));
    Legacy empty;
    net::ReadStream emptyInput(encoded.data(), encoded.size());
    CHECK(proto944::Read(emptyInput, empty) && emptyInput.remaining() == 0 &&
          empty.legacyRequestId == 1 && empty.legacyTransactions && empty.legacyTransactions->empty());

    const std::vector<uint8_t> nested{0x01, 0x02, 0x07, 0x02, 0x03, 0x04, 0x09, 0x01, 0x0B};
    Legacy decoded;
    net::ReadStream input(nested.data(), nested.size());
    CHECK(proto944::Read(input, decoded) && input.remaining() == 0);
    CHECK(decoded.legacyRequestId == -1 && decoded.legacyTransactions &&
          decoded.legacyTransactions->size() == 2);
    if (decoded.legacyTransactions && decoded.legacyTransactions->size() == 2) {
        const auto& first = (*decoded.legacyTransactions)[0];
        const auto& second = (*decoded.legacyTransactions)[1];
        CHECK(first.containerId == 7 && first.changedSlots.size() == 2 &&
              first.changedSlots[0].slotId == 3 && first.changedSlots[1].slotId == 4);
        CHECK(second.containerId == 9 && second.changedSlots.size() == 1 &&
              second.changedSlots[0].slotId == 11);
    }
    CHECK(net::EncodeChecked(decoded, encoded) && encoded == nested);
    const std::vector<uint8_t> truncated{0x02};
    net::ReadStream missing(truncated.data(), truncated.size());
    CHECK(!proto944::Read(missing, decoded));
}

static void SharedDefaultSwitch() {
    using Switch = switch_fixture::SharedDefaultSwitch;
    Switch value;
    value.tail = 0xA5;
    std::vector<uint8_t> encoded;
    for (const uint8_t selector : {0, 4}) {
        value.selector = selector;
        value.payload.emplace<2>(0xBEEF);
        CHECK(net::EncodeChecked(value, encoded));
        CHECK((encoded == std::vector<uint8_t>{selector, 0xA5}));
        const std::vector<uint8_t> literal{selector, 0xA5};
        net::ReadStream input(literal.data(), literal.size());
        CHECK(switch_fixture::Read(input, value) && input.remaining() == 0 &&
              value.selector == selector && value.payload.index() == 0 && value.tail == 0xA5);
    }
    for (const uint8_t selector : {1, 2, 9}) {
        value.selector = selector;
        value.payload.emplace<1>(switch_fixture::SharedPayload{0x33, {0x44, 0x55}});
        const std::vector<uint8_t> literal{selector, 0x33, 0x02, 0x44, 0x55, 0xA5};
        CHECK(net::EncodeChecked(value, encoded) && encoded == literal);
        Switch decoded;
        net::ReadStream input(literal.data(), literal.size());
        CHECK(switch_fixture::Read(input, decoded) && input.remaining() == 0 &&
              decoded.selector == selector && decoded.payload.index() == 1 && decoded.tail == 0xA5);
        if (const auto* payload = std::get_if<1>(&decoded.payload))
            CHECK(payload->tag == 0x33 && payload->bytes == std::vector<uint8_t>({0x44, 0x55}));
    }
    value.selector = 3;
    value.payload.emplace<2>(0xBEEF);
    CHECK(net::EncodeChecked(value, encoded));
    CHECK((encoded == std::vector<uint8_t>{0x03, 0xEF, 0xBE, 0xA5}));
    Switch word;
    const std::vector<uint8_t> wordLiteral{0x03, 0xEF, 0xBE, 0xA5};
    net::ReadStream wordInput(wordLiteral.data(), wordLiteral.size());
    CHECK(switch_fixture::Read(wordInput, word) && wordInput.remaining() == 0 &&
          word.payload.index() == 2 && std::get<2>(word.payload) == 0xBEEF && word.tail == 0xA5);
    value.selector = 9;
    CHECK(!net::EncodeChecked(value, encoded));
    value.payload.emplace<0>();
    CHECK(!net::EncodeChecked(value, encoded));
    const std::vector<uint8_t> truncated{0x09, 0x33, 0x02, 0x44};
    net::ReadStream missing(truncated.data(), truncated.size());
    CHECK(!switch_fixture::Read(missing, value));

    switch_fixture::VoidDefaultSwitch absent;
    absent.selector = 9;
    absent.payload = 0x99;
    absent.tail = 0xA5;
    CHECK(net::EncodeChecked(absent, encoded));
    CHECK((encoded == std::vector<uint8_t>{0x09, 0xA5}));
    const std::vector<uint8_t> absentLiteral{0x09, 0xA5};
    net::ReadStream absentInput(absentLiteral.data(), absentLiteral.size());
    CHECK(switch_fixture::Read(absentInput, absent) && absentInput.remaining() == 0 &&
          !absent.payload && absent.tail == 0xA5);
    absent.selector = 1;
    CHECK(!net::EncodeChecked(absent, encoded));
}

static void PrimitiveShapes() {
    const std::vector<uint8_t> body{
        3,
        // Line 128 with color bytes in network order and a required end point.
        0x80, 1, 1, 0, 0, 0, 0, 0, 0, 1, 0x33, 0x22, 0x11, 0xFF, 0, 0, 4,
        0, 0, 0x80, 0x3F, 0, 0, 0, 0x40, 0, 0, 0x40, 0x40,
        // Text has an independent data variant and a new float after its optional background.
        129, 1, 1, 4, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 'A', 1, 0, 0, 0, 0xC0, 0x3F, 1, 0, 1,
        // No shape type removes line 128. The Last variant is still present.
        0x80, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    };
    PrimitiveShapesPacket packet;
    CHECK(Decode(body, packet) && packet.shapes.size() == 3);
    if (packet.shapes.size() == 3) {
        const auto& line = packet.shapes[0];
        CHECK(line.networkId == 128 && line.type == PrimitiveShapeType::Line &&
              line.color == 0x332211FF && line.shapeDataType == PrimitiveShapeShapeDataType::Line);
        const auto* endpoint = std::get_if<ShapeLine>(&line.extraShapeData);
        CHECK(endpoint && endpoint->endLocation.x == 1 && endpoint->endLocation.y == 2 &&
              endpoint->endLocation.z == 3);
        const auto* text = std::get_if<ShapeText>(&packet.shapes[1].extraShapeData);
        CHECK(text && text->text == "A" && text->lineGapHeight == 1.5f && text->useRotation &&
              text->depthTest && !text->showBackface && text->showBackfaceText);
        CHECK(packet.shapes[2].networkId == 128 && !packet.shapes[2].type &&
              std::holds_alternative<std::monostate>(packet.shapes[2].extraShapeData));
        CHECK(net::Encode(packet) == body);
    }
    for (int protocol : {975, 1001, 2168, 2193}) {
        const net::context::ScopedSettings context({protocol, -1});
        std::vector<uint8_t> legacy{1, 1, 1, 4, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 'A'};
        if (protocol == 975)
            legacy.push_back(1);
        legacy.insert(legacy.end(), {1, 0});
        if (protocol == 975) {
            const std::vector<uint8_t> optionalFlags{1, 1, 1, 1, 1, 1};
            legacy.insert(legacy.end(), optionalFlags.begin(), optionalFlags.end());
        } else {
            legacy.insert(legacy.end(), {1, 1, 1});
        }
        PrimitiveShapesPacket legacyPacket;
        CHECK(Decode(legacy, legacyPacket) && legacyPacket.shapes.size() == 1);
        if (legacyPacket.shapes.size() == 1) {
            const auto* text = std::get_if<ShapeText>(&legacyPacket.shapes[0].extraShapeData);
            CHECK(text && text->text == "A" && text->lineGapHeight == 0 && text->depthTest &&
                  text->showBackface && text->showBackfaceText);
            CHECK(net::Encode(legacyPacket) == legacy);
        }
    }
}

int main() {
    GameTestRequest();
    UpdateBlockSynced();
    PrimitiveShapes();
    LegacyRequestSwitch();
    SharedDefaultSwitch();
    {
        SetTimePacket p;
        p.time = -5000;
        const std::vector<uint8_t> body = net::Encode(p);
        CHECK((body == std::vector<uint8_t>{0x8F, 0x4E}));
        SetTimePacket q;
        CHECK(Decode(body, q) && q.time == -5000);
    }
    {
        CommandRequestPacket p;
        p.command = "/time query daytime";
        p.origin.uuid = net::RandomUuidV4();
        p.origin.type = "player";
        p.version = "52";
        const std::vector<uint8_t> body = net::Encode(p);
        CHECK(body.size() == 1 + p.command.size() + (1 + 6) + 16 + 1 + 8 + 1 + (1 + 2));
        CHECK(body[0] == p.command.size());
        CHECK(body[1 + p.command.size()] == 6);
        CHECK(body.back() == '2');
        CommandRequestPacket q;
        CHECK(Decode(body, q));
        CHECK(q.command == p.command && q.origin.uuid == p.origin.uuid);
        CHECK(q.version == "52" && !q.internal && q.origin.type == "player" && q.origin.playerEntityId == 0);

        p.origin.type = "test";
        p.origin.playerEntityId = -9;
        CommandRequestPacket r;
        CHECK(Decode(net::Encode(p), r) && r.origin.playerEntityId == -9 && r.origin.type == "test");
    }
    {
        PlayerAuthInputPacket p;
        p.inputData = {InputData::Up, InputData::BlockAction};
        p.inputMode = PlayerAuthInputPacketInputMode::Mouse;
        p.interactionModel = PlayerAuthInputPacketInteractionModel::Crosshair;
        p.tick = 5;
        const auto plain = net::Encode(p);
        CHECK(plain.size() == 4 + 4 + 12 + 8 + 4 + (1 + 2) + 1 + 1 + 1 + 8 + 1 + 12 + 5 + 8 + 12 + 8);
        PlayerAuthInputPacketBlockActionEntry e;
        e.action = Action::StartBreak;
        e.position = {1, 64, 2};
        e.face = 1;
        p.blockAction = std::vector<PlayerAuthInputPacketBlockActionEntry>{e};
        PlayerAuthInputPacket q;
        CHECK(Decode(net::Encode(p), q) && q.blockAction && q.blockAction->size() == 1 &&
              (*q.blockAction)[0].position.y == 64 && q.inputData.size() == 2 && q.tick == 5);
    }
    {
        TextPacket p;
        p.category = TextPacketCategory::Authored;
        p.type = TextPacketType::Chat;
        p.sourceName = "Steve";
        p.message = "hello";
        const std::vector<uint8_t> body = net::Encode(p);
        CHECK(body[0] == 0 && body[1] == 1 && body[2] == 1);
        TextPacket q;
        CHECK(Decode(body, q) && q.sourceName == "Steve" && q.message == "hello");

        p.category = TextPacketCategory::Parameters;
        p.type = TextPacketType::Translation;
        p.parameters = {"a", "b"};
        TextPacket r;
        CHECK(Decode(net::Encode(p), r) && r.parameters.size() == 2 && r.parameters[1] == "b");
    }
    {
        UpdateAbilitiesPacket p;
        p.entityUniqueId = 77;
        AbilityLayers layer;
        layer.type = AbilityLayersType::Base;
        layer.allowed = 1u << 10;
        layer.enabled = 1u << 10;
        layer.flySpeed = 0.05f;
        p.abilities.push_back(layer);
        UpdateAbilitiesPacket q;
        CHECK(Decode(net::Encode(p), q) && q.entityUniqueId == 77 && q.abilities.size() == 1);
        CHECK(q.abilities[0].allowed == (1u << 10) && q.abilities[0].flySpeed == 0.05f);
    }
    {
        PlayerActionPacket p;
        p.runtimeEntityId = 3;
        p.position = {10, -64, -20};
        PlayerActionPacket q;
        CHECK(Decode(net::Encode(p), q) && q.position.x == 10 && static_cast<int32_t>(q.position.y) == -64 &&
              q.position.z == -20);
    }
    {

        const std::vector<uint8_t> wire{0xa8, 0xf8, 0xd8, 0xbd, 0xfe, 0xa8, 0xca, 0x6d, 0x00, 0xc0, 0x9c,
                                        0x44, 0x71, 0x3d, 0xdb, 0x42, 0x00, 0x00, 0x63, 0x44, 0x00, 0x00,
                                        0x00, 0x00, 0x00, 0x00, 0xb4, 0x42, 0x00, 0x00, 0xb4, 0x42, 0x02,
                                        0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x63};
        MovePlayerPacket captured;
        CHECK(Decode(wire, captured) && captured.runtimeId == 61688408706530344ULL &&
              captured.position.x == 1254.0f && captured.teleport && captured.tick == 99);
        CHECK(net::Encode(captured) == wire);
        TakeItemEntityPacket pickup;
        pickup.runtimeEntityId = 7;
        pickup.target = 61688408706530344ULL;
        const std::vector<uint8_t> pickupWire{7, 0xa8, 0xf8, 0xd8, 0xbd, 0xfe, 0xa8, 0xca, 0x6d};
        CHECK(net::Encode(pickup) == pickupWire);
        TakeItemEntityPacket received;
        CHECK(Decode(pickupWire, received) && received.target == pickup.target);
        MovePlayerPacket p;
        p.mode = MovePlayerPacketMode::Teleport;
        p.teleport = MovePlayerPacketTeleport{MovePlayerPacketTeleportCause::Command, LegacyEntityType{}};
        p.tick = 99;
        MovePlayerPacket q;
        CHECK(Decode(net::Encode(p), q) && q.teleport &&
              q.teleport->cause == MovePlayerPacketTeleportCause::Command && q.tick == 99);

        p.mode = MovePlayerPacketMode::Normal;
        p.teleport.reset();
        MovePlayerPacket r;
        CHECK(Decode(net::Encode(p), r) && !r.teleport && r.tick == 99);
    }
    {
        ResourcePackClientResponsePacket p;
        p.responseStatus = ResourcePackClientResponsePacketResponseStatus::Completed;
        p.responseStatusName = "resourcepackstackfinished";
        const std::vector<uint8_t> body = net::Encode(p);
        CHECK(body.size() == 27 && body[0] == 3 && body[1] == 25);
    }
    {
        RequestNetworkSettingsPacket p;
        p.clientProtocol = 2225;
        CHECK((net::Encode(p) == std::vector<uint8_t>{0, 0, 0x08, 0xB1}));
        NetworkSettingsPacket ns;
        CHECK(Decode({1, 0, 0, 0, 0, 0, 0, 0, 0, 0}, ns) && ns.compressionThreshold == 1);
        for (int protocol : {944, 975, 1001, 2168, 2193, 2225}) {
            const net::context::ScopedSettings settings({protocol, -1});
            const uint16_t value = protocol == 2225 ? 65535 : 2;
            const std::vector<uint8_t> bytes{
                1, 0, static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8), 0, 0, 0, 0, 0, 0};
            CHECK(Decode(bytes, ns) && ns.compressionAlgorithm == NetworkSettingsPacketCompressionAlgorithm::None);
            CHECK(net::Encode(ns) == bytes);
        }
    }
    {
        net::PacketDispatcher dispatcher;
        int calls = 0;
        int32_t seen = 0;
        dispatcher.On<SetTimePacket>([&](const SetTimePacket& p) {
            calls++;
            seen = p.time;
        });
        dispatcher.On<SetTimePacket>([&](const SetTimePacket&) { calls++; });
        SetTimePacket p;
        p.time = 12000;
        const std::vector<uint8_t> body = net::Encode(p);
        CHECK(dispatcher.Dispatch(SetTimePacket::kId, body.data(), body.size()) ==
              net::PacketDispatcher::Result::Handled);
        CHECK(calls == 2 && seen == 12000);
        CHECK(dispatcher.Dispatch(SetTimePacket::kId, body.data(), 0) ==
              net::PacketDispatcher::Result::Malformed);
        CHECK(dispatcher.Dispatch(9999, body.data(), body.size()) ==
              net::PacketDispatcher::Result::Unhandled);
        CHECK(calls == 2);
        int partialCalls = 0;
        dispatcher.OnPartial<SetTimePacket>([&](const SetTimePacket&) { partialCalls++; });
        CHECK(dispatcher.Dispatch(SetTimePacket::kId, body.data(), 0) ==
              net::PacketDispatcher::Result::Malformed);
        CHECK(calls == 2 && partialCalls == 1);
    }
    {
        MobEquipmentPacket air;
        air.runtimeEntityId = 1;
        air.windowId = static_cast<WindowID>(0);
        std::vector<uint8_t> body;
        CHECK(net::EncodeChecked(air, body));
        CHECK((body ==
               std::vector<uint8_t>{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));

        MobEquipmentPacket stick;
        stick.runtimeEntityId = 1;
        stick.item.networkId = 5;
        stick.item.count = 3;
        stick.item.blockRuntimeId = 0;
        stick.slot = 2;
        stick.selectedSlot = 2;
        std::vector<uint8_t> encoded;
        CHECK(net::EncodeChecked(stick, encoded));
        const std::vector<uint8_t> expected{0x01, 0x05, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00,
                                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00};
        CHECK(encoded == expected);
        MobEquipmentPacket back;
        CHECK(Decode(encoded, back) && back.item.networkId == 5 && back.item.count == 3 && back.slot == 2);

        stick.item.stackId = 9;
        stick.item.hasStackId = true;
        std::vector<uint8_t> withStack;
        CHECK(net::EncodeChecked(stick, withStack));
        MobEquipmentPacket backStack;
        CHECK(Decode(withStack, backStack) && backStack.item.hasStackId && backStack.item.stackId &&
              *backStack.item.stackId == 9);
    }
    {
        std::string failed;
        int skipped = 0;
        CHECK(RoundTripAll(failed, skipped) == 0);
        if (!failed.empty())
            std::printf("round trip failures:\n%s", failed.c_str());
    }
    CHECK(std::string(PacketName(SetTimePacket::kId)) == "set_time");
    CHECK(std::string(PacketName(LevelChunkPacket::kId)) == "level_chunk");

    {
        net::context::SetProtocol(944);
        ResourcePackClientResponsePacket p;
        p.responseStatus = ResourcePackClientResponsePacketResponseStatus::HaveAllPacks;
        p.responseStatusName = "downloadingfinished";
        CHECK((net::Encode(p) == std::vector<uint8_t>{0x03, 0x00, 0x00}));
        p.responseStatus = ResourcePackClientResponsePacketResponseStatus::Completed;
        CHECK((net::Encode(p) == std::vector<uint8_t>{0x04, 0x00, 0x00}));
        ResourcePackClientResponsePacket q;
        CHECK(Decode(std::vector<uint8_t>{0x03, 0x00, 0x00}, q) &&
              q.responseStatus == ResourcePackClientResponsePacketResponseStatus::HaveAllPacks);

        PlayerAuthInputPacket in;
        in.inputData = {InputData::Up, InputData::Sneaking, InputData::BlockAction};
        PlayerAuthInputPacketBlockActionEntry e;
        e.action = Action::StartBreak;
        e.position = {1, 64, 2};
        e.face = 1;
        in.blockAction = std::vector<PlayerAuthInputPacketBlockActionEntry>{e};
        in.tick = 7;
        PlayerAuthInputPacket out;
        CHECK(Decode(net::Encode(in), out));
        CHECK(out.tick == 7 && out.inputData.size() == 3 && out.blockAction && out.blockAction->size() == 1 &&
              (*out.blockAction)[0].position.y == 64);
        net::context::SetProtocol(0);
    }
    for (const int version : {0, 944, 975, 1001, 2168, 2193}) {

        net::context::SetProtocol(version);
        const std::vector<uint8_t> wire{0x05, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10, 0x40, 0x41};
        MoveEntityPacket move;
        CHECK(Decode(wire, move) && move.rotation.pitch == 0x10 && move.rotation.yaw == 0x40 &&
              move.rotation.headYaw == 0x41);
    }
    for (const int version : {944, 975, 1001, 2168, 2193}) {
        net::context::SetProtocol(version);
        std::string failed;
        int skipped = 0;
        CHECK(RoundTripAll(failed, skipped) == 0);
        if (!failed.empty())
            std::printf("round trip failures at %d:\n%s", version, failed.c_str());
    }
    net::context::SetProtocol(0);

    std::printf(failures ? "%d FAILED\n" : "packet self-tests passed\n", failures);
    return failures ? 1 : 0;
}
