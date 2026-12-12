#pragma once
#include "util/ServerAddress.hpp"
#include "network/java/JavaVersions.hpp"
namespace perlin::java {
    enum class TargetProtocol : uint32_t { Bedrock = 0, Java189 = 47, Java1122 = 340 };
    inline constexpr std::string_view kScheme = "java://";
    inline constexpr std::string_view kScheme1122 = "java+340://";
    inline TargetProtocol ProtocolForTarget(std::string_view s) {
        s = str::TrimView(s);
        if (s.starts_with(kScheme1122))
            return TargetProtocol::Java1122;
        if (s.starts_with(kScheme))
            return TargetProtocol::Java189;
        return TargetProtocol::Bedrock;
    }
    inline bool IsTarget(std::string_view s) {
        return ProtocolForTarget(s) != TargetProtocol::Bedrock;
    }
    inline Version VersionForTarget(std::string_view s) {
        return ProtocolForTarget(s) == TargetProtocol::Java1122 ? Version::Release1122 : Version::Release189;
    }
    inline std::string_view Scheme(TargetProtocol protocol) {
        switch (protocol) {
        case TargetProtocol::Java189:
            return kScheme;
        case TargetProtocol::Java1122:
            return kScheme1122;
        default:
            return {};
        }
    }
    inline std::string Address(std::string_view s) {
        s = str::TrimView(s);
        s.remove_prefix(Scheme(ProtocolForTarget(s)).size());
        return std::string(s);
    }
    inline std::string Target(std::string_view s, TargetProtocol protocol) {
        return std::string(Scheme(protocol)) + Address(s);
    }
    inline std::string Target(std::string_view s, bool java) {
        return Target(s, java ? TargetProtocol::Java189 : TargetProtocol::Bedrock);
    }
    inline bool ParseTarget(std::string_view s, std::string& host, uint16_t& port) {
        s = str::TrimView(s);
        s.remove_prefix(Scheme(ProtocolForTarget(s)).size());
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
