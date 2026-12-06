#pragma once
#include <string_view>

namespace perlin::java {
    // Process-local opt-in, set once before application or worker initialization.
    inline bool experimentEnabled = false;
    inline bool ExperimentEnabled() { return experimentEnabled; }
    inline bool EnableExperiment(std::string_view arg) {
        if (arg != "--java-experiment") return false;
        experimentEnabled = true;
        return true;
    }
    inline bool JavaEntryVisible(bool isJava) { return !isJava || ExperimentEnabled(); }
}
