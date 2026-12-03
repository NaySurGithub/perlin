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
    // Generate properties from the world selection, never append unchecked values or reuse an external server's ports.
    inline bool Properties(std::ostream& out, const screen::WorldLaunch& world, int distance, uint16_t port) {
        if (!SafeFolder(world.folder) || !SafeProperty(world.seedText) || port < 1024 || port == 65535)
            return false;
        static constexpr const char* modes[] = {"survival", "creative", "adventure"};
        static constexpr const char* difficulties[] = {"peaceful", "easy", "normal", "hard"};
        out << "server-name=Perlin Singleplayer\ntransport=nethernet\nserver-ip=127.0.0.1\n"
            << "server-port=" << port << "\nserver-portv6=" << port + 1 << '\n'
            << "enable-lan-visibility=false\nonline-mode=true\nmax-players=1\n"
            << "level-name=" << world.folder << '\n'
            << "gamemode=" << modes[std::clamp(world.gameMode, 0, 2)] << '\n'
            << "difficulty=" << difficulties[std::clamp(world.difficulty, 0, 3)] << '\n'
            << "allow-cheats=" << (world.cheats ? "true" : "false") << '\n'
            << "force-gamemode=false\nview-distance=" << std::clamp(distance, 5, 96) << '\n';
        if (world.fresh)
            out << "level-seed=" << world.seedText << '\n';
        return out.good();
    }
    inline bool WriteProperties(const std::filesystem::path& root, const screen::WorldLaunch& world, int distance,
                                uint16_t port) {
        std::ofstream out(root / "server.properties", std::ios::binary | std::ios::trunc);
        if (!Properties(out, world, distance, port)) return false;
        out.close();
        return out.good();
    }
}
