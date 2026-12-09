#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <algorithm>
namespace perlin::runtime_assets {
    using Files = std::map<std::string, std::vector<uint8_t>>;
    inline constexpr size_t MaxBytes = 8u << 20, MaxTotal = 64u << 20, MaxFiles = 256;
    inline bool Path(const std::string& s) {
        if (s.empty() || s.size() > 240 || s.front() == '/' || s.back() == '/')
            return false;
        size_t start = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i == s.size() || s[i] == '/') {
                const auto part = s.substr(start, i - start);
                if (part.empty() || part == "." || part == "..")
                    return false;
                start = i + 1;
            } else {
                const auto c = static_cast<unsigned char>(s[i]);
                if (c < 32 || c == 127 || c == '\\' || c == ':')
                    return false;
            }
        }
        return true;
    }
    inline bool Valid(const Files& files) {
        if (files.size() > MaxFiles)
            return false;
        size_t total = 0;
        for (const auto& [path, data] : files) {
            if (!Path(path) || data.size() > MaxBytes - total)
                return false;
            total += data.size();
        }
        return true;
    }
    inline size_t Bytes(const Files& f) {
        size_t total = 0;
        for (const auto& [_, v] : f)
            total += v.size();
        return total;
    }
}
