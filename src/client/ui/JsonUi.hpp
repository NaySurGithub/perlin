#pragma once
#include "util/JsonValue.hpp"
#include <jsonui/detail/JsonUi.hpp>

namespace perlin::ui {
    using jsonui::engine::Vars;
    using jsonui::engine::Node;
    using jsonui::engine::DeferredFactory;
    using jsonui::engine::FactoryControl;
    using jsonui::engine::BuildReport;
    using jsonui::engine::BuildTree;
    using jsonui::engine::CompileFactory;
    using jsonui::engine::Substitute;

    class UiLibrary : public jsonui::engine::UiLibrary {
    public:
        UiLibrary();
        void PreservePackHud(bool preserve);
        void DeferFormatColors();
        void PublishFormatColors();
    };
}
