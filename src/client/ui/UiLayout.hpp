#pragma once
#include "client/ui/JsonUi.hpp"
#include "client/systems/resources/FontKind.hpp"
#include "client/systems/sprites/UiTextureMeta.hpp"
#include <jsonui/detail/UiLayout.hpp>

namespace perlin::ui {
    using jsonui::engine::FactoryItem;
    using jsonui::engine::UiData;
    using jsonui::engine::AnimHost;
    using jsonui::engine::LNode;

    using jsonui::engine::EvaluationCache;
    using jsonui::engine::LayoutDigest;

    // Older external jsonui checkouts only expose the tree overload.
    template <class Cache> uint64_t CachedLayoutDigest(Cache& cache) {
        if constexpr (requires { cache.Digest(); })
            return cache.Digest();
        else
            return LayoutDigest(*cache.Tree());
    }

    struct UiServices : jsonui::engine::UiServices {};

    std::unique_ptr<LNode> EvaluateTree(const Node& root, const UiData& data, const UiServices& services,
                                        float guiW, float guiH);

    // Incremental evaluation: reuses every control of the previous result whose bindings did not
    // change. The result belongs to `cache`; call cache.Reset() when the compiled tree is rebuilt.
    const LNode* EvaluateTree(const Node& root, const UiData& data, const UiServices& services,
                              EvaluationCache& cache, float guiW, float guiH);
}
