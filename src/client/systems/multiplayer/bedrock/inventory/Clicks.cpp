#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameRaw;
    using inventory::SameStack;
    void GameSession::BedrockInvClick(int addr, bool right) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor)
            return;
        InvEnqueue([this, addr, right](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            InventoryMover mover{*this, r};
            auto& S = InvInfoLocked(addr);
            auto& C = InvInfoLocked(kInvCursor);
            const ItemV4& sRaw = InvRawLocked(addr);
            const ItemV4& cRaw = InvRawLocked(kInvCursor);
            if (addr == kInvOutput) {
                if (S.Empty() || inventoryState.craftedRecipe < 0 ||
                    inventoryState.craftedRecipe >= static_cast<int>(inventoryState.recipes.size()))
                    return false;
                if (!C.Empty() && (!SameStack(cRaw, sRaw) || C.count + S.count > MaxStack(C.name)))
                    return false;
                const ItemStackInfo outInfo = S;
                const ItemV4 outRaw = sRaw;
                mover.CraftPrelude(
                    outInfo, outRaw,
                    inventoryState.recipes[static_cast<size_t>(inventoryState.craftedRecipe)].netId,
                    inventoryState.workbenchOpen);
                inventory.output = outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = outRaw;
                inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
                inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
                const bool moved = mover.Move(kInvOutput, kInvCursor, outInfo.count);
                InvRecomputeOutputLocked();
                return moved;
            }
            const bool cEmpty = C.Empty(), sEmpty = S.Empty();
            if (inventory.furnaceKind >= 0 && addr == kInvChest0 + 2 && !cEmpty &&
                (sEmpty || !SameStack(sRaw, cRaw)))
                return false;
            if (!cEmpty) {
                if (addr >= kInvArmor0 && addr < kInvOffhand && ArmorSlotOf(C.name) != addr - kInvArmor0)
                    return false;
                if (addr == kInvOffhand && !OffhandAllowed(C.name))
                    return false;
                if (addr == kInvHorse0 && !C.name.contains("saddle"))
                    return false;
                if (addr == kInvHorse0 + 1 && !C.name.contains("horse_armor") && !C.name.contains("carpet"))
                    return false;
            }
            const int max = cEmpty ? 64 : MaxStack(C.name);
            if (!right) {
                if (cEmpty) {
                    if (sEmpty)
                        return false;
                    mover.Move(addr, kInvCursor, S.count);
                } else if (sEmpty) {
                    mover.Move(kInvCursor, addr, C.count);
                } else if (SameStack(sRaw, cRaw)) {
                    const int n = std::min(C.count, max - S.count);
                    if (n <= 0)
                        return false;
                    mover.Move(kInvCursor, addr, n);
                } else {
                    mover.Swap(kInvCursor, addr);
                }
            } else {
                if (cEmpty) {
                    if (sEmpty)
                        return false;
                    mover.Move(addr, kInvCursor, (S.count + 1) / 2);
                } else if (sEmpty) {
                    mover.Move(kInvCursor, addr, 1);
                } else if (SameStack(sRaw, cRaw)) {
                    if (S.count >= max)
                        return false;
                    mover.Move(kInvCursor, addr, 1);
                } else {
                    mover.Swap(kInvCursor, addr);
                }
            }
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return !r.actions.empty();
        });
    }

    void GameSession::BedrockInvShiftClick(int addr) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor)
            return;
        InvEnqueue([this, addr](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            InventoryMover mover{*this, r};
            auto& S = InvInfoLocked(addr);
            if (S.Empty())
                return false;
            const std::vector<std::pair<int, int>> mainThenHotbar = {{9, 35}, {0, 8}};
            bool ok = false;
            if (addr == kInvOutput) {
                if (inventoryState.craftedRecipe < 0 ||
                    inventoryState.craftedRecipe >= static_cast<int>(inventoryState.recipes.size()))
                    return false;
                ItemStackInfo outInfo = S;
                ItemV4 outRaw = InvRawLocked(addr);
                int room = 0;
                for (int d = 0; d < 36; ++d) {
                    const auto& dst = InvInfoLocked(d);
                    const auto& raw = InvRawLocked(d);
                    if (raw.count == dst.count && dst.Empty() == (raw.networkId == 0) && !LockedInSlot(raw) &&
                        (dst.Empty() || SameStack(raw, outRaw)))
                        room += std::max(0, MaxStack(outInfo.name) - dst.count);
                }
                // Perlite accepts up to 64 recipe executions in one request. A
                // normal crafting-grid stack also holds at most 64 ingredients.
                int crafts = std::min(64, room / outInfo.count);
                for (int i = 0; i < (inventoryState.workbenchOpen ? 9 : 4); ++i) {
                    const int input = CraftGridAddress(inventoryState.workbenchOpen, i);
                    const auto& stack = InvInfoLocked(input);
                    if (!stack.Empty()) {
                        const auto& raw = InvRawLocked(input);
                        if (raw.networkId == 0 || raw.count != stack.count || LockedInSlot(raw))
                            return false;
                        crafts = std::min(crafts, stack.count);
                    }
                }
                if (crafts == 0)
                    return false;
                mover.CraftPrelude(
                    outInfo, outRaw,
                    inventoryState.recipes[static_cast<size_t>(inventoryState.craftedRecipe)].netId,
                    inventoryState.workbenchOpen, static_cast<uint8_t>(crafts));
                outInfo.count *= crafts;
                outRaw.count = static_cast<uint16_t>(outInfo.count);
                inventory.output = outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = outRaw;
                inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
                inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
                ok = mover.QuickMove(kInvOutput, {{0, 8}, {9, 35}}) && inventory.output.Empty();
                inventory.output = ItemStackInfo{};
                inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
                InvRecomputeOutputLocked();
                return ok;
            }
            if (addr >= kInvChest0) {
                ok = mover.QuickMove(addr, {{0, 8}, {9, 35}});
            } else if (addr < 36 && inventory.furnaceKind >= 0) {
                const std::string n = S.name.starts_with("minecraft:") ? S.name.substr(10) : S.name;
                const bool fuel = n == "coal" || n == "charcoal" || n == "coal_block" || n == "lava_bucket" ||
                                  n == "blaze_rod" || n == "stick" || n.ends_with("_planks") ||
                                  n.contains("_log") || n == "dried_kelp_block" || n == "bamboo";
                const int target = fuel ? kInvChest0 + 1 : kInvChest0;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < 36 && inventory.chestOpen && inventory.chestSlots > 0) {
                ok = mover.QuickMove(addr, {{kInvChest0, kInvChest0 + inventory.chestSlots - 1}});
            } else if (addr >= kInvHorse0) {
                ok = mover.QuickMove(addr, mainThenHotbar);
            } else if (addr < 36 && inventory.horseOpen &&
                       ((S.name.contains("saddle") && inventory.horse[0].Empty()) ||
                        ((S.name.contains("horse_armor") || S.name.contains("carpet")) &&
                         inventory.horse[1].Empty()))) {
                const int target = S.name.contains("saddle") ? kInvHorse0 : kInvHorse0 + 1;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < 36 && inventory.horseOpen && inventory.horseChestSlots > 0) {
                ok = mover.QuickMove(addr, {{kInvHorse0 + 2, kInvHorse0 + 1 + inventory.horseChestSlots}});
            } else if (addr < 36) {
                const int slot = ArmorSlotOf(S.name);
                if (slot >= 0 && InvInfoLocked(kInvArmor0 + slot).Empty())
                    ok = mover.QuickMove(addr, {{kInvArmor0 + slot, kInvArmor0 + slot}});
                if (!ok)
                    ok = mover.QuickMove(addr, addr < 9 ? std::vector<std::pair<int, int>>{{9, 35}}
                                                        : std::vector<std::pair<int, int>>{{0, 8}});
            } else {
                ok = mover.QuickMove(addr, mainThenHotbar);
            }
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return ok;
        });
    }

    void GameSession::BedrockInvHotbarKey(int addr, int hotbar) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor || hotbar < 0 || hotbar > 8 || addr == hotbar)
            return;
        InvEnqueue([this, addr, hotbar](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            InventoryMover mover{*this, r};
            const ItemStackInfo A = InvInfoLocked(addr), H = InvInfoLocked(hotbar);
            const bool addrEmpty = A.Empty(), hotbarEmpty = H.Empty();
            if (addrEmpty && hotbarEmpty)
                return false;
            if (addr == kInvOutput) {
                if (addrEmpty || inventoryState.craftedRecipe < 0 ||
                    inventoryState.craftedRecipe >= static_cast<int>(inventoryState.recipes.size()))
                    return false;
                if ((!hotbarEmpty && !SameStack(InvRawLocked(hotbar), InvRawLocked(kInvOutput))) ||
                    H.count + A.count > MaxStack(A.name) || LockedInSlot(InvRawLocked(hotbar)))
                    return false;
                const ItemStackInfo outInfo = A;
                ItemV4 outRaw = InvRawLocked(addr);
                mover.CraftPrelude(
                    outInfo, outRaw,
                    inventoryState.recipes[static_cast<size_t>(inventoryState.craftedRecipe)].netId,
                    inventoryState.workbenchOpen);
                inventory.output = outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = outRaw;
                inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
                inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
                const bool ok = mover.QuickMove(kInvOutput, {{hotbar, hotbar}});
                inventory.output = ItemStackInfo{};
                inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
                InvRecomputeOutputLocked();
                return ok;
            }
            const auto fits = [&](const ItemStackInfo& item) {
                if (item.Empty())
                    return true;
                if (addr >= kInvArmor0 && addr < kInvOffhand)
                    return ArmorSlotOf(item.name) == addr - kInvArmor0;
                if (addr == kInvOffhand)
                    return OffhandAllowed(item.name);
                if (addr == kInvHorse0)
                    return item.name.contains("saddle");
                if (addr == kInvHorse0 + 1)
                    return item.name.contains("horse_armor") || item.name.contains("carpet");
                if (inventory.furnaceKind >= 0 && addr == kInvChest0 + 2)
                    return false;
                return true;
            };
            if (!fits(H))
                return false;
            if (hotbarEmpty)
                mover.Move(addr, hotbar, A.count);
            else if (addrEmpty)
                mover.Move(hotbar, addr, H.count);
            else
                mover.Swap(hotbar, addr);
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return true;
        });
    }

    void GameSession::BedrockInvSwapOffhand(int addr) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvOffhand || addr == kInvCursor || addr == kInvOutput)
            return;
        InvEnqueue([this, addr](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            InventoryMover mover{*this, r};
            const auto& S = InvInfoLocked(addr);
            const auto& O = InvInfoLocked(kInvOffhand);
            if (S.Empty() && O.Empty())
                return false;
            if (!S.Empty() && !OffhandAllowed(S.name))
                return false;
            if (!O.Empty() && addr >= kInvArmor0 && addr < kInvOffhand &&
                ArmorSlotOf(O.name) != addr - kInvArmor0)
                return false;
            mover.Swap(addr, kInvOffhand);
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return true;
        });
    }

    void GameSession::BedrockSwapOffhand() {
        int slot = 0;
        {
            std::lock_guard lock(statusMutex);
            slot = std::clamp(inventory.selected, 0, 8);
        }
        InvSwapOffhand(slot);
    }

    GameSession::CreativeCatalog GameSession::Creative() const {
        std::lock_guard lock(statusMutex);
        return creative;
    }

    uint32_t GameSession::CreativeVersion() const {
        std::lock_guard lock(statusMutex);
        return creative.version;
    }

    void GameSession::BedrockInvSpread(const std::vector<int>& slots, int mode) {
        if (slots.empty())
            return;
        InvEnqueue([this, slots, mode](ItemStackRequest& r) {
            InventoryMover mover{*this, r};
            auto& C = InvInfoLocked(kInvCursor);
            if (C.Empty())
                return false;
            const ItemV4 cRaw = InvRawLocked(kInvCursor);
            const int max = MaxStack(C.name);
            std::vector<int> valid;
            for (int a : slots) {
                if (a < 0 || (a >= kInvSlots && a < kInvChest0) || a >= kInvTotal || a == kInvCursor ||
                    a == kInvOutput)
                    continue;
                if (a >= kInvArmor0 && a < kInvOffhand && ArmorSlotOf(C.name) != a - kInvArmor0)
                    continue;
                if (a == kInvOffhand && !OffhandAllowed(C.name))
                    continue;
                const ItemStackInfo& S = InvInfoLocked(a);
                if (!S.Empty() && !SameStack(InvRawLocked(a), cRaw))
                    continue;
                if (a >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                        a - kInvChest0 >= inventory.chestSlots ||
                                        (inventory.furnaceKind >= 0 && a == kInvChest0 + 2)))
                    continue;
                if (std::ranges::find(valid, a) == valid.end())
                    valid.push_back(a);
            }
            if (valid.empty())
                return false;
            const int total = C.count;
            const int each = mode == 1 ? 1 : std::max(1, total / static_cast<int>(valid.size()));
            for (int a : valid) {
                if (InvInfoLocked(kInvCursor).Empty())
                    break;
                const int room = max - InvInfoLocked(a).count;
                const int n = std::min({each, room, InvInfoLocked(kInvCursor).count});
                if (n <= 0)
                    continue;
                mover.Move(kInvCursor, a, n);
            }
            for (int a : valid)
                if (IsCraftAddr(a)) {
                    InvRecomputeOutputLocked();
                    break;
                }
            return !r.actions.empty();
        });
    }

}
