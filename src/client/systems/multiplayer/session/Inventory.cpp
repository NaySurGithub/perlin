#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::InvBusy() const {
        if (IsJava())
            return JavaInvBusy();
        return inventoryState.Busy();
    }

    void GameSession::InvPump() {
        // Preserve queued clicks and container closes for resume; an in-flight
        // request can still be acknowledged by the running network pump.
        if (IsEmbeddedPaused())
            return;
        if (IsJava())
            JavaInventoryPump();
        else
            inventoryState.Pump();
    }

    void GameSession::InvFillRecipe(int index) {
        if (!IsJava())
            inventoryState.FillRecipe(index);
    }

    void GameSession::InvCreativeClone(int addr) {
        if (IsJava())
            JavaInvCreativeClone(addr);
        else
            inventoryState.CreativeClone(addr);
    }

    void GameSession::InvCreativePlace(int addr) {
        if (IsJava())
            JavaClick(addr, 0, 0);
        else
            inventoryState.CreativePlace(addr);
    }

    void GameSession::InvCreativeTake(uint32_t entryId, int mode) {
        if (!IsJava())
            inventoryState.CreativeTake(entryId, mode);
    }

    void GameSession::InvDestroyCursor() {
        if (IsJava())
            JavaClick(-999, 0, 0);
        else
            inventoryState.DestroyCursor();
    }

    void GameSession::InvDropCursor(bool whole) {
        if (IsJava())
            JavaClick(-999, whole ? 0 : 1, 0);
        else
            inventoryState.DropCursor(whole);
    }

    bool GameSession::SendDropRequest(int slot, int count) {
        if (IsJava())
            return JavaClick(slot, count <= 0 ? 1 : 0, 4);
        return inventoryState.SendDropRequest(slot, count);
    }

    bool GameSession::SwapInventorySlots(int a, int b) {
        if (IsJava())
            return JavaSwapInventorySlots(a, b);
        return inventoryState.SwapInventorySlots(a, b);
    }

    void GameSession::InvDropSlot(int addr, bool whole) {
        if (IsJava())
            JavaClick(addr, whole ? 1 : 0, 4);
        else
            inventoryState.DropSlot(addr, whole);
    }

    void GameSession::InvReturnCursor() {
        if (!IsJava())
            inventoryState.ReturnCursor();
    }

    GameSession::FurnaceProgress GameSession::Furnace() const {
        if (IsJava())
            return JavaFurnace();
        return inventoryState.Furnace();
    }

    void GameSession::InvClick(int addr, bool right) {
        if (IsJava())
            JavaInvClick(addr, right);
        else
            inventoryState.Click(addr, right);
    }

    void GameSession::InvShiftClick(int addr) {
        if (IsJava())
            JavaClick(addr, 0, 1);
        else
            inventoryState.ShiftClick(addr);
    }

    void GameSession::InvHotbarKey(int addr, int hotbar) {
        if (IsJava())
            JavaInvHotbarKey(addr, hotbar);
        else
            inventoryState.HotbarKey(addr, hotbar);
    }

    void GameSession::InvSwapOffhand(int addr) {
        if (!IsJava())
            inventoryState.SwapOffhand(addr);
    }

    void GameSession::SwapOffhand() {
        if (IsJava())
            JavaSwapOffhand();
        else
            inventoryState.SwapOffhand();
    }

    void GameSession::InvSpread(const std::vector<int>& slots, int mode) {
        if (IsJava())
            JavaInvSpread(slots, mode);
        else
            inventoryState.Spread(slots, mode);
    }
}
