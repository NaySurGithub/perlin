#pragma once

#include <chrono>
#include <deque>

#include "client/systems/multiplayer/session/Views.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaSlot.hpp"

namespace perlin {
    class GameSession;
}

namespace perlin::java {
    class InventoryActions {
    public:
        // ItemStack.stackSize changes made by the client before the server's slot update.
        void AdjustHeldCount(int delta, bool offhand = false);
        bool SendCreativeSlot(int slot, const java::Slot& item);
        java::Slot HeldStack() const;
        bool PickBlock(int x, int y, int z);
        bool PickEntity(uint64_t target);
        bool PickItem(int item, int damage);
        java::Slot PlayerStack(int playerSlot) const;
        bool HandleWindowPacket(uint32_t id, java::Reader& in);
        perlin::session::ItemStackInfo DescribeItem(const java::Slot& item);
        void SyncInventoryLocked();
        bool Click(int addr, int button, int mode);
        void ResetWindowLocked();
        bool OpenInventory();
        bool CloseInventory();
        void Pump();
        bool OpenMountInventory();
        bool TakeServerClosedInventory();
        bool Busy() const;
        void CreativeClone(int addr);
        bool SwapInventorySlots(int a, int b);
        perlin::session::FurnaceProgress Furnace() const;
        void ClickSlot(int addr, bool right);
        void HotbarKey(int addr, int hotbar);
        void SwapOffhand();
        void Spread(const std::vector<int>& slots, int mode);

    private:
        struct ClickRequest {
            int slot, button, mode;
        };
        std::deque<ClickRequest> clicks;
        std::deque<uint16_t> pendingClicks;
        std::chrono::steady_clock::time_point clickAt{};
        int lastClickAddr = -1;
        std::chrono::steady_clock::time_point lastClickAt{};
        bool awaitWindowSync = false, awaitCursorSync = false;
        bool closeWanted = false;

        friend class perlin::GameSession;
        explicit InventoryActions(GameSession& game);
        bool ClickLocked(int slot, int button, int mode);
        int WireSlotLocked(int addr) const;

        GameSession& game;
    };
}
