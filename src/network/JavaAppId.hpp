#pragma once
#include <string>
#include <string_view>
#include <utility>

namespace perlin::java {
    inline constexpr std::string_view kDefaultAppId = "419c8513-64e4-4863-8a04-e95ae5f4f780";

    inline bool ValidAppId(std::string_view id) {
        if (id.size() != 36) return false;
        for (size_t i = 0; i < id.size(); ++i) {
            const char c = id[i];
            if (i == 8 || i == 13 || i == 18 || i == 23) {
                if (c != '-') return false;
            } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                return false;
            }
        }
        return id != "00000000-0000-0000-0000-000000000000";
    }

    inline std::string NormalizeAppId(std::string_view id) {
        if (!ValidAppId(id)) return {};
        std::string result(id);
        for (char& c : result) if (c >= 'A' && c <= 'F') c += 'a' - 'A';
        return result;
    }

    // Parsed on startup, before account workers are created. Not persisted in settings.
    inline std::string appIdOverride;
    inline bool SetAppIdOverride(std::string_view id) {
        auto normalized = NormalizeAppId(id);
        if (normalized.empty()) return false;
        appIdOverride = std::move(normalized);
        return true;
    }
    inline std::string ResolveAppId(std::string_view cli, std::string_view env, std::string_view build) {
        return NormalizeAppId(!cli.empty() ? cli : !env.empty() ? env : !build.empty() ? build : kDefaultAppId);
    }
}
