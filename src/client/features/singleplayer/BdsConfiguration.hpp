#pragma once
#include "client/features/singleplayer/WorldLaunch.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <ostream>

namespace perlin::bds {
    inline bool SafeProperty(const std::string& value) {
        return value.find_first_of("\r\n\0", 0, 3) == std::string::npos;
    }
    inline bool SafeFolder(const std::string& value) {
        return !value.empty() && value != "." && value != ".." && SafeProperty(value) &&
               value.find_first_of("/\\:") == std::string::npos;
    }
    inline bool SafeOwner(std::string_view xuid, std::string_view gamertag) {
        return !xuid.empty() && xuid.size() <= 20 && std::ranges::all_of(xuid, [](char c) { return c >= '0' && c <= '9'; }) &&
               !gamertag.empty() && SafeSettingText(gamertag);
    }
    inline std::string JsonString(std::string_view v) {
        std::string out = "\"";
        for (char c : v) {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out + '"';
    }
    // Only the authenticated, selected account is permitted. Do not use default
    // operator globally: on an unexpected network interface that would grant
    // other clients admin. Rewrite our private runtime's ACL before each launch.
    inline bool OwnerFiles(std::ostream& permissions, std::ostream& allowlist, std::string_view xuid, std::string_view name) {
        if (!SafeOwner(xuid, name)) return false;
        permissions << "[{\"permission\":\"operator\",\"xuid\":" << JsonString(xuid) << "}]\n";
        allowlist << "[{\"name\":" << JsonString(name) << ",\"xuid\":" << JsonString(xuid)
                  << ",\"ignoresPlayerLimit\":false}]\n";
        return permissions.good() && allowlist.good();
    }
    inline bool WriteOwnerFiles(const std::filesystem::path& root, std::string_view xuid, std::string_view name) {
        if (!SafeOwner(xuid, name)) return false;
        std::ofstream permissions(root / "permissions.json", std::ios::binary | std::ios::trunc);
        std::ofstream allowlist(root / "allowlist.json", std::ios::binary | std::ios::trunc);
        if (!OwnerFiles(permissions, allowlist, xuid, name)) return false;
        permissions.close(); allowlist.close();
        return permissions.good() && allowlist.good();
    }
    inline bool Properties(std::ostream& out, const screen::WorldLaunch& world, int distance, uint16_t port) {
        if (!SafeFolder(world.folder) || !SafeProperty(world.seedText) || port < 1024 || port == 65535 ||
            !ValidValues(SettingsPage::Properties, world.bdsProperties)) return false;
        static constexpr const char* modes[] = {"survival", "creative", "adventure"};
        static constexpr const char* difficulties[] = {"peaceful", "easy", "normal", "hard"};
        out << "transport=nethernet\nserver-ip=127.0.0.1\n"
            << "server-port=" << port << "\nserver-portv6=" << port + 1 << '\n'
            << "enable-lan-visibility=false\nonline-mode=true\nmax-players=1\nallow-list=true\n"
            << "default-player-permission-level=member\nallow-inbound-script-debugging=false\n"
            << "level-name=" << world.folder << '\n'
            << "gamemode=" << modes[std::clamp(world.gameMode, 0, 2)] << '\n'
            << "difficulty=" << difficulties[std::clamp(world.difficulty, 0, 3)] << '\n'
            << "allow-cheats=" << (world.cheats ? "true" : "false") << '\n';
        for (const auto& setting : kProperties) {
            if (setting.kind == K::Managed) continue;
            const auto value = Value(world.bdsProperties, setting);
            if (std::string_view(setting.key) == "view-distance" && value == "auto")
                out << setting.key << '=' << std::clamp(distance, 5, 96) << '\n';
            else
                out << setting.key << '=' << value << '\n';
        }
        if (world.fresh) out << "level-seed=" << world.seedText << '\n';
        return out.good();
    }
    inline bool WriteProperties(const std::filesystem::path& root, const screen::WorldLaunch& world, int distance,
                                uint16_t port) {
        std::ofstream out(root / "server.properties", std::ios::binary | std::ios::trunc);
        if (!Properties(out, world, distance, port)) return false;
        out.close();
        return out.good();
    }
    // Server properties are shared at runtime, so persist only each world's
    // validated user overrides beside its save and reload them on every launch.
    inline constexpr const char* kSettingsFile = ".perlin-bds-properties";
    inline Values ReadWorldProperties(const std::filesystem::path& save) {
        Values values;
        std::ifstream in(save / kSettingsFile);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto split = line.find('=');
            if (split == line.npos) continue;
            const auto key = line.substr(0, split), value = line.substr(split + 1);
            if (const auto* setting = FindSetting(SettingsPage::Properties, key); setting && ValidValue(*setting, value))
                values[key] = value;
        }
        return values;
    }
    inline bool WriteWorldProperties(const std::filesystem::path& save, const Values& values) {
        if (!ValidValues(SettingsPage::Properties, values)) return false;
        std::ofstream out(save / kSettingsFile, std::ios::binary | std::ios::trunc);
        for (const auto& [key, value] : values) out << key << '=' << value << '\n';
        out.close();
        return out.good();
    }
}
