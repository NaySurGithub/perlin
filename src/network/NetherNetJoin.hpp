#pragma once
#include "network/Transport.hpp"
#include <algorithm>
#include <string_view>

namespace perlin::nethernet {
    inline bool ValidJoinVersion(std::string_view version) {
        if (version.empty() || version.size() > 32) return false;
        int dots = 0;
        bool digit = false;
        for (char c : version) {
            if (c >= '0' && c <= '9') digit = true;
            else if (c == '.' && digit && dots < 3) { ++dots; digit = false; }
            else return false;
        }
        return digit && dots > 0;
    }
    inline bool ValidDecimal(std::string_view value, size_t limit) {
        return !value.empty() && value.size() <= limit &&
               std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; });
    }
    inline std::string JoinRegistrationPath(const NetherNetServerInfo& info, uint64_t id) {
        const bool older = info.protocol >= kOldestBedrockProtocol && info.protocol < kBedrockProtocol;
        const auto version = older && ValidJoinVersion(info.version) ? info.version : kBedrockVersion;
        return "/v1/join?version=" + version + "&protocol=" +
               std::to_string(older ? info.protocol : kBedrockProtocol) + "&platform=1&id=" + std::to_string(id);
    }
    inline bool ValidJoinRegistrationPath(std::string_view path) {
        constexpr std::string_view prefix = "/v1/join?version=";
        if (!path.starts_with(prefix)) return false;
        path.remove_prefix(prefix.size());
        const auto protocol = path.find("&protocol=");
        if (protocol == path.npos || !ValidJoinVersion(path.substr(0, protocol))) return false;
        path.remove_prefix(protocol + std::string_view("&protocol=").size());
        const auto platform = path.find("&platform=1&id=");
        if (platform == path.npos || !ValidDecimal(path.substr(0, platform), 10)) return false;
        path.remove_prefix(platform + std::string_view("&platform=1&id=").size());
        return ValidDecimal(path, 20);
    }
}
