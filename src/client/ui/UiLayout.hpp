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

    struct UiServices : jsonui::engine::UiServices {};

    std::unique_ptr<LNode> EvaluateTree(const Node& root, const UiData& data, const UiServices& services,
                                        float guiW, float guiH);
}
