#pragma once
#include <string>

namespace perlin {
    std::string LatestSamplesRevision();
    namespace assets { struct Job; }
    bool DownloadPinnedSamples(const std::string& targetDir, const std::string& revision,
                               assets::Job& job, bool optional = false);
    bool DownloadSamples(const std::string& targetDir);
}
