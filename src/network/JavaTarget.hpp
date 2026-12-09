#pragma once
#include "util/ServerAddress.hpp"
namespace perlin::java {
    inline constexpr std::string_view kScheme = "java://";
    inline bool IsTarget(std::string_view s) {
        return str::TrimView(s).starts_with(kScheme);
    }
    inline std::string Address(std::string_view s) {
        s = str::TrimView(s);
        if (IsTarget(s))
            s.remove_prefix(kScheme.size());
        return std::string(s);
    }
    inline std::string Target(std::string_view s, bool java) {
        auto address = Address(str::TrimView(s));
        return java ? std::string(kScheme) + address : address;
    }
    inline bool ParseTarget(std::string_view s, std::string& host, uint16_t& port) {
        s = str::TrimView(s);
        if (IsTarget(s))
            s.remove_prefix(kScheme.size());
        if (s.empty() || s.find_first_of("/?#@ \t\r\n") != std::string_view::npos)
            return false;
        if (!ParseServerAddress(s, host, port))
            return false;
        const bool explicitPort = s.starts_with('[')
                                      ? !s.ends_with(']')
                                      : s.find(':') != std::string_view::npos && s.find(':') == s.rfind(':');
        if (!explicitPort)
            port = 25565;
        else {
            const auto text = s.substr(s.rfind(':') + 1);
            if (text.empty() || text.find_first_not_of("0123456789") != std::string_view::npos)
                return false;
        }
        return !host.empty() && host.size() <= 255;
    }
    inline bool Loopback(std::string_view host) {
        return host == "127.0.0.1" || host == "::1" || host == "localhost";
    }
}
