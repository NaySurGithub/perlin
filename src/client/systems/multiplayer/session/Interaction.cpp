#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3],
                                         const float eye[3], int use, const int dest[3], bool repeat) {
        if (IsJava())
            return javaPlayer.UseOnBlock(bx, by, bz, face, click);
        return interactions.SendUseItemOnBlock(bx, by, bz, face, click, eye, use, dest, repeat);
    }

    bool GameSession::SendUseItemInAir(const float eye[3], bool held) {
        if (IsJava())
            return javaPlayer.SendUseItemInAir(eye, held);
        return interactions.SendUseItemInAir(eye, held);
    }

    bool GameSession::SendReleaseItem(const float eye[3]) {
        if (IsJava())
            return javaPlayer.SendReleaseItem();
        return interactions.SendReleaseItem(eye);
    }

    bool GameSession::SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) {
        if (IsJava())
            return javaPlayer.SendAttack(targetRuntimeId);
        return interactions.SendAttackEntity(targetRuntimeId, eye, click);
    }

    bool GameSession::SendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) {
        if (IsJava())
            return javaPlayer.SendInteractEntity(targetRuntimeId, eye, click);
        return interactions.SendInteractEntity(targetRuntimeId, eye, click);
    }

    bool GameSession::SendLeaveVehicle() {
        if (IsJava())
            return false; // Java riders dismount with the sneak flag of C0C.
        return interactions.SendLeaveVehicle();
    }

    bool GameSession::SendPickBlock(int bx, int by, int bz) {
        if (IsJava())
            return javaInventory.PickBlock(bx, by, bz);
        return interactions.SendPickBlock(bx, by, bz);
    }

    bool GameSession::SendCreditsFinished() {
        if (IsJava())
            return javaPlayer.SendCreditsFinished();
        return interactions.SendCreditsFinished();
    }

    bool GameSession::SendPickEntity(uint64_t runtimeId) {
        if (IsJava())
            return javaInventory.PickEntity(runtimeId);
        return interactions.SendPickEntity(runtimeId);
    }

    bool GameSession::SendDropSelected(int count) {
        if (IsJava())
            return javaPlayer.DropSelected(count);
        return interactions.SendDropSelected(count);
    }

    bool GameSession::OpenInventory() {
        if (IsJava())
            return javaInventory.OpenInventory();
        return inventoryState.OpenInventory();
    }

    bool GameSession::OpenMountInventory() {
        // EntityPlayerSP.sendHorseInventory: C0B OPEN_INVENTORY while riding a horse.
        if (IsJava())
            return javaInventory.OpenMountInventory();
        return inventoryState.OpenMountInventory();
    }

    bool GameSession::CloseInventory() {
        if (IsJava())
            return javaInventory.CloseInventory();
        return inventoryState.CloseInventory();
    }

    bool GameSession::TakeServerClosedInventory() {
        if (IsJava())
            return javaInventory.TakeServerClosedInventory();
        return inventoryState.TakeServerClosedInventory();
    }

    bool GameSession::SendStopSleeping() {
        if (!IsJava())
            return SendPlayerAction(6, 0, 0, 0, 0);
        java::Writer p;
        p.Var(static_cast<uint32_t>(motionState.runtimeId));
        p.Var(2);
        p.Var(0);
        return javaPackets.Send(0x0b, p);
    }
}
