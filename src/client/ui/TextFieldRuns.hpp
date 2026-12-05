#pragma once
#include "client/ui/Scene.hpp"

namespace perlin::ui {
    std::vector<SceneRun> TextFieldRuns(const std::string& value, bool caretOn);
    std::string TextFieldPlain(const std::string& value, bool caretOn);
}
