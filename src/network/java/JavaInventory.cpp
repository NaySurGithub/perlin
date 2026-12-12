#include "network/java/JavaInventory.hpp"

namespace perlin::java {
int Inventory::PlayerSize() const { return hasOffhand ? 46 : 45; }

bool Inventory::CanTake(int slot) const { return !canTake || canTake(slot); }

void Inventory::Open(uint8_t id, WindowSpec spec) {
            if (!window)
                playerAction = action;
            window = id;
            kind = spec.kind;
            container.assign(spec.slots, {});
            action = 0;
            std::fill(std::begin(property), std::end(property), 0);
            dragEvent = dragMode = 0;
            dragSlots.clear();
        }

void Inventory::Close() {
            if (window)
                action = playerAction;
            window = 0;
            kind = WindowKind::Player;
            container.clear();
            cursor = {};
            std::fill(std::begin(property), std::end(property), 0);
            dragEvent = dragMode = 0;
            dragSlots.clear();
        }

void Inventory::ResetPlayer() {
            Close();
            player = {};
            action = playerAction = 0;
        }

int Inventory::Size() const { return window ? static_cast<int>(container.size()) + 36 : PlayerSize(); }

int Inventory::Own() const { return window ? static_cast<int>(container.size()) : 9; }

int Inventory::PlayerWire(int slot) const {
            if (slot < 0 || slot >= PlayerSize())
                return -1;
            if (!window)
                return slot;
            return slot >= 9 && slot < 45 ? static_cast<int>(container.size()) + slot - 9 : -1;
        }

Slot* Inventory::At(int slot) {
            if (slot < 0 || slot >= Size())
                return nullptr;
            if (!window)
                return &player[slot];
            if (slot < static_cast<int>(container.size()))
                return &container[slot];
            return &player[slot - static_cast<int>(container.size()) + 9];
        }

const Slot* Inventory::At(int slot) const { return const_cast<Inventory*>(this)->At(slot); }

bool Inventory::Set(int id, int slot, Slot value) {
            if (id == -1 && slot == -1) {
                cursor = std::move(value);
                return true;
            }
            if (id == -2) {
                if (slot >= 0 && slot < 9)
                    slot += 36;
                else if (slot >= 36 && slot < 40)
                    slot = 44 - slot;
                else if (hasOffhand && slot == 40)
                    slot = 45;
                else if (slot < 9 || slot >= 36)
                    return false;
                id = 0;
            }
            if (id == 0 && slot >= 0 && slot < PlayerSize()) {
                player[slot] = std::move(value);
                return true;
            }
            if (id != window || !window)
                return false;
            if (auto* s = At(slot)) {
                *s = std::move(value);
                return true;
            }
            return false;
        }

bool Inventory::SetAll(int id, std::vector<Slot> slots) {
            if (id == 0) {
                if (slots.size() != static_cast<size_t>(PlayerSize()))
                    return false;
                std::move(slots.begin(), slots.end(), player.begin());
                return true;
            }
            if (id != window || !window || slots.size() != static_cast<size_t>(Size()))
                return false;
            for (size_t i = 0; i < slots.size(); ++i)
                *At(static_cast<int>(i)) = std::move(slots[i]);
            return true;
        }

void Inventory::PutStacks(std::vector<Slot>& slots) {
            const int n = std::min(Size(), static_cast<int>(slots.size()));
            for (int i = 0; i < n; ++i)
                *At(i) = std::move(slots[static_cast<size_t>(i)]);
        }

bool Inventory::CraftResult(int slot) const {
            return slot == 0 && (kind == WindowKind::Player || kind == WindowKind::Workbench);
        }

bool Inventory::Output(int slot) const {
            return CraftResult(slot) || (kind == WindowKind::Furnace && slot == 2) ||
                   ((kind == WindowKind::Anvil || kind == WindowKind::Villager) && slot == 2);
        }

bool Inventory::WholeTake(int slot) const {
            return CraftResult(slot) ||
                   ((kind == WindowKind::Anvil || kind == WindowKind::Villager) && slot == 2);
        }

bool Inventory::PlayerSlot(int slot) const { return window ? slot >= Own() : slot >= 5; }

bool Inventory::Valid(int slot, const Slot& stack) const {
            if (Empty(stack))
                return false;
            if (PlayerSlot(slot)) {
                if (!window && slot >= 5 && slot <= 8)
                    return ArmorSlot(stack.id) == slot;
                return true;
            }
            if (Output(slot))
                return false;
            switch (kind) {
            case WindowKind::Furnace:
                return slot != 1 || FurnaceFuel(stack.id) || stack.id == 325;
            case WindowKind::Brewing:
                if (slot < 3)
                    return HoldsPotion(stack.id) || (hasOffhand && (stack.id == 438 || stack.id == 441));
                if (slot == 4 && hasOffhand)
                    return stack.id == 377;
                // Modern potions use PotionType NBT, including dragon breath.
                return PotionIngredient(stack.id, stack.damage) ||
                       (hasOffhand && stack.id == 437);
            case WindowKind::Enchanting:
                return slot == 0 || (stack.id == 351 && stack.damage == 4);
            case WindowKind::Beacon:
                return stack.id == 388 || stack.id == 264 || stack.id == 266 || stack.id == 265;
            case WindowKind::Horse:
                if (slot == 0)
                    return stack.id == 329 && Empty(container[0]);
                if (slot == 1)
                    return horseArmor && stack.id >= 417 && stack.id <= 419;
                return true;
            default:
                return true;
            }
        }

int Inventory::Limit(int slot, const Slot& stack) const {
            if (!window && slot >= 5 && slot <= 8)
                return 1;
            if (PlayerSlot(slot))
                return 64;
            switch (kind) {
            case WindowKind::Furnace:
                return slot == 1 && stack.id == 325 ? 1 : 64;
            case WindowKind::Brewing:
                return slot < 3 ? 1 : 64;
            case WindowKind::Enchanting:
                return slot == 0 ? 1 : 64;
            case WindowKind::Beacon:
                return 1;
            default:
                return 64;
            }
        }

void Inventory::PickupCrafting(int slot, const Slot& result) {
            if (!CraftResult(slot))
                return;
            const int first = 1, last = kind == WindowKind::Player ? 5 : 10;
            bool same = true, any = false;
            for (int i = first; i < last; ++i) {
                auto* s = At(i);
                if (s && !Empty(*s)) {
                    any = true;
                    Count(*s, s->count - 1);
                    if (Empty(*s))
                        same = false;
                }
            }
            auto* out = At(0);
            if (!out)
                return;
            *out = same && any && !Empty(result) ? result : Slot{};
        }

void Inventory::OnPickup(int slot, const Slot& taken) {
            PickupCrafting(slot, taken);
            if (pickupHook && !CraftResult(slot) && Output(slot))
                pickupHook(slot, taken);
        }

Slot Inventory::Decr(int slot, int amount) {
            auto* s = At(slot);
            if (!s || Empty(*s))
                return {};
            if (WholeTake(slot)) {
                Slot r = *s;
                *s = {};
                return r;
            }
            amount = std::min(amount, s->count);
            Slot r = WithCount(*s, amount);
            Count(*s, s->count - amount);
            return r;
        }

bool Inventory::MergeStack(Slot& stack, int start, int end, bool reverse) {
            bool moved = false;
            if (Stackable(stack)) {
                for (int i = reverse ? end - 1 : start; !Empty(stack) && (reverse ? i >= start : i < end);
                     i += reverse ? -1 : 1) {
                    auto* dst = At(i);
                    if (!dst || Empty(*dst) || !SameKind(*dst, stack))
                        continue;
                    const int max = StackLimit(stack.id), total = dst->count + stack.count;
                    if (total <= max) {
                        Count(*dst, total);
                        stack = {};
                        moved = true;
                    } else if (dst->count < max) {
                        Count(stack, stack.count - (max - dst->count));
                        Count(*dst, max);
                        moved = true;
                    }
                }
            }
            if (!Empty(stack)) {
                for (int i = reverse ? end - 1 : start; reverse ? i >= start : i < end;
                     i += reverse ? -1 : 1) {
                    auto* dst = At(i);
                    if (!dst || !Empty(*dst))
                        continue;
                    *dst = stack;
                    stack = {};
                    moved = true;
                    break;
                }
            }
            return moved;
        }

}
