#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace perlin {
    inline constexpr const char* kBundledPackName = "Vibrant Visuals";
    inline constexpr const char* kPathTracingPackName = "Path-Tracing (RTX) [Experimental]";
    inline std::string BundledLower(const std::string& name) {
        std::string lower;
        for (char c : name)
            lower += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        return lower;
    }
    inline bool IsPathTracingName(const std::string& name) {
        const auto lower = BundledLower(name);
        return lower == "path-tracing (rtx) [experimental]" || lower == "path-tracing (rtx)";
    }
    inline bool IsBundledName(const std::string& name) {
        return BundledLower(name) == "vibrant visuals" || IsPathTracingName(name);
    }
    const char* BundledPathTracingMeta();
    const char* BundledShaderMeta();
    bool BundledShaderBytes(const std::string& backend, const std::string& shader, const uint8_t*& data,
                            size_t& size);
}
