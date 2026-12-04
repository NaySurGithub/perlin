#pragma once
#include <string_view>
#include <cstddef>
namespace perlin::entity::policy {
    // Render-controller bone patterns can contain '*' anywhere, not only at the end.
    inline bool BoneMatches(std::string_view pattern, std::string_view bone) {
        size_t i=0, j=0, star=std::string_view::npos, retry=0;
        while (j < bone.size()) {
            if (i < pattern.size() && pattern[i] == '*') { star=i++; retry=j; }
            else if (i < pattern.size() && pattern[i] == bone[j]) { ++i; ++j; }
            else if (star != std::string_view::npos) { i=star+1; j=++retry; }
            else return false;
        }
        while (i < pattern.size() && pattern[i] == '*') ++i;
        return i == pattern.size();
    }
    inline bool ClassicName(std::string_view name) {
        return name.empty() || name == "geometry.humanoid.custom" || name == "geometry.humanoid.customSlim";
    }
}
