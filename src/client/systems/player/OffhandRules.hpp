#pragma once
#include "client/systems/model/HudState.hpp"

#include <string>
#include <string_view>

namespace perlin::offhand {
    inline std::string Bare(const std::string& n) {
        return n.starts_with("minecraft:") ? n.substr(10) : n;
    }

    inline bool Weapon(const ui::HudItem& item) {
        const std::string n = Bare(item.name);
        return n.ends_with("_sword") || n.ends_with("_axe") || n.ends_with("_spear") || n == "mace" ||
               n == "trident";
    }

    inline bool MainIdle(const ui::HudItem& main, std::string_view target = {}) {
        const std::string n = Bare(main.name);
        if (main.Empty())
            return true;
        if (main.blockRuntimeId != 0 || (main.name.contains(':') && !main.name.starts_with("minecraft:")))
            return false;
        if (n.ends_with("_axe") && !n.ends_with("_pickaxe"))
            return !(target.ends_with("_log") || target.ends_with("_wood") || target.ends_with("_stem") ||
                     target.ends_with("_hyphae") || target.contains("copper") || target.contains("bamboo"));
        if (n.ends_with("_shovel") || n.ends_with("_hoe"))
            return !(target.contains("dirt") || target.contains("grass") || target.contains("campfire") ||
                     target.contains("podzol") || target.contains("mycelium") || target.contains("rooted"));
        return n.ends_with("_sword") || n.ends_with("_pickaxe") || n == "mace" ||
               n == "stick" || n == "diamond" || n == "emerald" || n == "coal" || n == "charcoal" ||
               n.ends_with("_ingot") || n.ends_with("_nugget");
    }

    inline bool UseOffhand(const ui::HudItem& main, const ui::HudItem& off, bool parity,
                           std::string_view target = {}) {
        return parity && !off.Empty() && MainIdle(main, target);
    }

    inline bool AttackOffhand(const ui::HudItem& main, const ui::HudItem& off, bool parity) {
        return parity && main.Empty() && Weapon(off);
    }

    inline const ui::HudItem& UseItem(const ui::HudItem& main, const ui::HudItem& off, bool parity) {
        return UseOffhand(main, off, parity) ? off : main;
    }
}
