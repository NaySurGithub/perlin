#pragma once
#include <algorithm>
#include <vector>
#include "util/Strings.hpp"

namespace perlin::packstack {
    // Bedrock sends the highest-priority pack first. Convert to application order
    // (lowest to highest) for layered asset lookup. Never
    // append downloaded but unselected packs or substitute a different version.
    template<class Offer, class Entry, class Missing>
    std::vector<Offer> Order(const std::vector<Offer>& offers, const std::vector<Entry>& stack,
                             Missing missing) {
        std::vector<Offer> ordered;
        ordered.reserve(stack.size());
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            const auto& entry = *it;
            const auto id = str::Lower(entry.uuid);
            const auto match = std::ranges::find_if(offers, [&](const auto& offer) {
                return offer.uuid == id && offer.version == entry.version;
            });
            if (match == offers.end()) {
                missing(entry);
                continue;
            }
            // If a malformed stack repeats an entry, keep its first (highest-priority) position.
            std::erase_if(ordered, [&](const auto& offer) {
                return offer.uuid == id && offer.version == entry.version;
            });
            ordered.push_back(*match);
        }
        return ordered;
    }
}
