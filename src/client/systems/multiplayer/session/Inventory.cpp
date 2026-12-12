#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    session::InventoryActions& GameSession::Inventory() {
        if (IsJava())
            return javaInventory;
        return inventoryState;
    }

    void GameSession::PumpInventory() {
        // Keep queued clicks until resume. The network pump can still accept an outstanding reply.
        if (!worldState.IsEmbeddedPaused())
            Inventory().Pump();
    }

    bool GameSession::DropInventorySlot(int slot, bool whole) {
        if (slot < 0 || slot > 35)
            return false;
        return Inventory().SendDropRequest(slot, whole ? 0 : 1);
    }

}
