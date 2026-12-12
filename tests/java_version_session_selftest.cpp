#include "client/systems/multiplayer/java/1.8.9/Session.hpp"
#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::java;
namespace sessions = perlin::java::session;
unsigned checks = 0;
void Check(bool value, const char* msg) {
    ++checks;
    if (!value) {
        std::cerr << "FAIL: " << msg << '\n';
        std::exit(1);
    }
}
int main() {
    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    Check(dynamic_cast<sessions::v189::Session*>(legacy.get()) != nullptr, "1.8.9 factory");
    Check(dynamic_cast<sessions::v1122::Session*>(modern.get()) != nullptr, "1.12.2 factory");
    Check(!sessions::Create(static_cast<Version>(999)), "unsupported protocol");
    Check(legacy->Protocol() == Version::Release189 && modern->Protocol() == Version::Release1122,
          "versions");
    Check(legacy->IncomingHandler(0x08) == 0x08 && modern->IncomingHandler(0x2f) == 0x08, "teleport routing");
    Check(!legacy->EncodeShared(999, {}) && !modern->EncodeShared(999, {}), "unregistered outgoing packets");
    Check(!legacy->Transport() && !modern->Transport(), "connection not constructed before open");
    const auto legacyInteract = legacy->EncodeInteract(150, true, std::nullopt);
    const auto modernInteract = modern->EncodeInteract(150, true, std::nullopt);
    Check(legacyInteract.id == 0x02 && legacyInteract.body.bytes == Bytes{0x96, 1, 0},
          "legacy interaction omits hand");
    Check(modernInteract.id == 0x0a && modernInteract.body.bytes == Bytes{0x96, 1, 0, 1},
          "modern offhand interaction");
    const std::array<float, 3> point{0.5f, 0, 1};
    const auto legacyAt = legacy->EncodeInteract(42, false, point);
    const auto modernAt = modern->EncodeInteract(42, false, point);
    Bytes coordinates{42, 2, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0x3f, 0x80, 0, 0};
    Check(legacyAt.body.bytes == coordinates, "legacy hit coordinates");
    coordinates.push_back(0);
    Check(modernAt.body.bytes == coordinates, "modern hand follows hit coordinates");
    const auto legacySwing = legacy->EncodeSwing(true);
    const auto modernSwing = modern->EncodeSwing(true);
    Check(legacySwing.id == 0x0a && legacySwing.body.bytes.empty(), "legacy swing has no body");
    Check(modernSwing.id == 0x1d && modernSwing.body.bytes == Bytes{1}, "modern swing uses offhand");
    const auto legacyAir = sessions::v189::EncodeUse(std::nullopt, {});
    const auto modernAir = sessions::v1122::EncodeUse(std::nullopt, true);
    Bytes air(11, 0xff);
    air.insert(air.end(), 3, 0);
    Check(legacyAir.id == 8 && legacyAir.body.bytes == air,
          "legacy air use includes sentinel and empty slot");
    Check(modernAir.id == 0x20 && modernAir.body.bytes == Bytes{1}, "modern air use has only the hand");
    const sessions::BlockHit hit{0, 0, 0, 3, point};
    const auto legacyBlock = sessions::v189::EncodeUse(hit, Slot{5, 1, 2, {}});
    const auto modernBlock = sessions::v1122::EncodeUse(hit, true);
    Check(legacyBlock.id == 8 &&
              legacyBlock.body.bytes == Bytes{0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 5, 1, 0, 2, 0, 8, 0, 16},
          "legacy placement includes item and fractional bytes");
    Check(modernBlock.id == 0x1f && modernBlock.body.bytes == Bytes{0, 0, 0, 0, 0, 0, 0, 0,    3,    1, 0x3f,
                                                                    0, 0, 0, 0, 0, 0, 0, 0x3f, 0x80, 0, 0},
          "modern placement includes hand and floats");
    std::vector<sessions::Packet> packets;
    auto emit = [&](const sessions::Packet& p) {
        packets.push_back(p);
        return true;
    };
    auto fail = [](const sessions::Packet&) {
        return false;
    };
    bool emitted = false;
    PositionLook pose{};
    for (int i = 0; i < 20; ++i)
        Check(legacy->EmitMovement(pose, false, emit, emitted) && emitted && packets.back().id == 3,
              "legacy tick ground packet");
    Check(legacy->EmitMovement(pose, false, emit, emitted) && packets.back().id == 4,
          "legacy position refresh");
    packets.clear();
    for (int i = 0; i < 19; ++i)
        Check(modern->EmitMovement(pose, false, emit, emitted) && !emitted, "modern stationary suppression");
    Check(packets.empty(), "no stationary packets");
    Check(!modern->EmitMovement(pose, false, fail, emitted) && !emitted, "failed modern refresh");
    Check(modern->EmitMovement(pose, false, emit, emitted) && emitted && packets.back().id == 0x0d,
          "retry refresh without lost history");
    pose.yaw = 45;
    Check(!modern->EmitMovement(pose, false, fail, emitted) && modern->ReportedYaw() == 0, "rollback yaw");
    Check(modern->EmitMovement(pose, false, emit, emitted) && modern->ReportedYaw() == 45 &&
              packets.back().id == 0x0f,
          "modern look");
    Check(legacy->ReportedYaw() == 0, "independent version history");
    modern->ResetMovement();
    Check(modern->ReportedYaw() == 0, "reset movement state");
    Writer w;
    for (double n : {1., 64., -2.})
        w.F64(n);
    w.F32(90);
    w.F32(10);
    w.U8(0);
    Reader r{w.bytes};
    sessions::Correction correction;
    Check(legacy->ReadCorrection(r, {}, correction) && correction.pose.position[1] == 64,
          "legacy correction");
    packets.clear();
    Check(legacy->EmitCorrection(correction, emit) && packets.size() == 1 && packets[0].id == 6,
          "legacy correction reply");
    w.Var(17);
    Reader modernRead{w.bytes};
    Check(modern->ReadCorrection(modernRead, {}, correction) && correction.confirmation == 17,
          "modern correction");
    packets.clear();
    Check(modern->EmitCorrection(correction, emit) && packets.size() == 2 && packets[0].id == 0 &&
              packets[0].body.bytes == Bytes{17} && packets[1].id == 0x0e,
          "modern confirm before move");
    w = {};
    w.U8(0);
    w.Var(0);
    w.U8(0x90);
    w.U8(6);
    w.Var(0);
    w.U8(3);
    w.U8(255);
    Reader meta{w.bytes};
    std::vector<Metadata> result;
    Check(modern->ReadMetadata(meta, "minecraft:player", true, true, result) && result.size() == 2,
          "metadata conversion");
    Check((result[0].integer & 0x80) && !(result[0].integer & 0x10),
          "elytra flag preserved independently of active hand");
    Check(result[1].index == v1122::kActiveHandMetadata && result[1].integer == 3, "offhand active flag");
    auto interaction = v1122::InteractEntity(300, v1122::Hand::Off);
    Check(interaction.id == v1122::Serverbound::UseEntity &&
              interaction.body.bytes == Bytes({0xac, 0x02, 0, 1}),
          "offhand entity interaction");
    interaction = v1122::InteractEntity(7, v1122::Hand::Off, std::array<float, 3>{1, 2, 3});
    Reader at{interaction.body.bytes};
    Check(at.Var() == 7 && at.Var() == 2 && at.F32() == 1 && at.F32() == 2 && at.F32() == 3 &&
              at.Var() == 1 && v1122::Complete(at),
          "interact-at hand follows vector");
    std::cout << "java_version_session_selftest: " << checks << " checks passed\n";
}
