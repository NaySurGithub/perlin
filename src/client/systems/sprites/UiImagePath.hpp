#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <vector>

namespace perlin::ui {
    // Candidate order is per resource-pack layer, never across all layers.
    inline std::vector<std::string> UiImageCandidates(std::string path) {
        std::replace(path.begin(), path.end(), '\\', '/');
        const std::filesystem::path p(path);
        if (path.empty() || p.is_absolute() || path.find(':') != std::string::npos) return {};
        for (const auto& part : p) if (part == "..") return {};
        const auto lower = [](std::string value) {
            for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return value;
        };
        const auto ext = lower(p.extension().string());
        const bool explicitExt = ext == ".png" || ext == ".tga" || ext == ".jpg" || ext == ".jpeg";
        std::vector<std::string> candidates;
        const auto add = [&](const std::string& name) {
            if (std::find(candidates.begin(), candidates.end(), name) == candidates.end()) candidates.push_back(name);
        };
        if (explicitExt) {
            add(path);
            add(p.parent_path().empty() ? lower(p.filename().string()) : (p.parent_path() / lower(p.filename().string())).generic_string());
        } else {
            for (const char* suffix : {".png", ".tga", ".jpg", ".jpeg"}) {
                add(path + suffix);
                add((p.parent_path() / lower(p.filename().string())).generic_string() + suffix);
            }
        }
        return candidates;
    }
}
