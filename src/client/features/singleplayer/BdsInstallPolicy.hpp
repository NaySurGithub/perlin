#pragma once

#include "client/features/singleplayer/BdsRuntime.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string_view>

namespace perlin::bds {
    // Update this descriptor together with the client protocol. Never download a
    // moving "latest" URL: it could upgrade a save to an incompatible version.
    struct Release {
        int protocol;
        std::string_view version, platform, sha256, executable;
        std::string Url() const {
            return "https://www.minecraft.net/bedrockdedicatedserver/bin-" + std::string(platform) +
                   "/bedrock-server-" + std::string(version) + ".zip";
        }
        std::string Key() const { return std::string(platform) + "-" + std::string(version); }
    };
    // URLs from Mojang's download links API; SHA-256 pins from Endstone's
    // release/1.26.66/metadata.json (Linux independently matches AUR pkgver).
    inline constexpr Release kLinuxRelease{2225, "1.26.66.1", "linux",
        "e87bcd95bec5cc34b065ca956825c6abb7a0c356ae79408302845069cecaa6bf", "bedrock_server"};
    inline constexpr Release kWindowsRelease{2225, "1.26.66.1", "win",
        "29b3fa28cc509cc11034f42d6be5e979263f7984f06fb465b4c42e3102e1d6ff", "bedrock_server.exe"};
#if defined(_WIN32)
    inline constexpr Release kRelease = kWindowsRelease;
#else
    inline constexpr Release kRelease = kLinuxRelease;
#endif
    inline constexpr uint64_t kMaxArchive = 512ull << 20;
    inline constexpr uint64_t kMaxExtracted = 2ull << 30;
    inline constexpr size_t kMaxEntries = 100000;

    inline std::string Lower(std::string_view s) {
        std::string r(s);
        for (auto& c : r) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return r;
    }
    inline std::optional<std::array<unsigned, 4>> VersionParts(std::string_view s) {
        std::array<unsigned, 4> result{};
        for (size_t i = 0; i < result.size(); ++i) {
            auto end = s.find('.');
            if ((i == 3) != (end == std::string_view::npos)) return {};
            auto part = s.substr(0, end);
            if (part.empty()) return {};
            auto [p, err] = std::from_chars(part.data(), part.data() + part.size(), result[i]);
            if (err != std::errc{} || p != part.data() + part.size()) return {};
            if (i != 3) s.remove_prefix(end + 1);
        }
        return result;
    }
    inline bool CanUpgrade(std::string_view installed, std::string_view target) {
        if (installed.empty()) return true;
        const auto a = VersionParts(installed), b = VersionParts(target);
        return a && b && *a <= *b;
    }
    // Use the same portable path policy on all platforms. Reject aliases to
    // Windows device names and alternate data streams even on Linux.
    inline std::optional<fs::path> ArchivePath(std::string_view name) {
        if (name.empty() || name.size() > 1024 || name.front() == '/') return {};
        if (name.back() == '/') name.remove_suffix(1);
        if (name.empty()) return {};
        fs::path path;
        while (!name.empty()) {
            const size_t slash = name.find('/');
            const auto component = name.substr(0, slash);
            if (component.empty() || component == "." || component == ".." || component.size() > 255 ||
                component.back() == '.' || component.back() == ' ') return {};
            for (unsigned char c : component)
                if (c < 32 || c == 127 || std::string_view("\\:<>\"|?*").find(c) != std::string_view::npos) return {};
            const auto base = Lower(component.substr(0, component.find('.')));
            if (base == "con" || base == "prn" || base == "aux" || base == "nul" ||
                (base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) &&
                 base[3] >= '0' && base[3] <= '9')) return {};
            path /= fs::path(std::u8string(component.begin(), component.end()));
            if (slash == std::string_view::npos) break;
            name.remove_prefix(slash + 1);
            if (name.empty()) return {};
        }
        return path;
    }
    inline bool ProtectedTree(const fs::path& relative) {
        if (relative.empty()) return true;
        const auto utf8 = relative.begin()->u8string();
        const auto top = Lower(std::string(utf8.begin(), utf8.end()));
        return top.empty() || top.front() == '.' || top == "worlds" || top == "backups" || top == "keys" ||
               top == "guest-libs" || top == "box64" || top == "bds.log" || top == "logs" || top == "crash_dumps";
    }
    inline bool MutableConfig(const fs::path& relative) {
        const auto utf8 = relative.generic_u8string();
        const auto name = Lower(std::string(utf8.begin(), utf8.end()));
        return name == "server.properties" || name == "allowlist.json" || name == "whitelist.json" ||
               name == "permissions.json" || name == "valid_known_packs.json";
    }
    inline std::string Utf8Path(const fs::path& path) {
        auto value = path.u8string();
        return {value.begin(), value.end()};
    }
    inline bool ValidExecutable(const fs::path& path, const Release& release) {
        if (release.platform == "linux") return ReadElfMachine(path) == ElfMachine::X86_64 && IsExecutable(path);
        // PE machine 0x8664 (AMD64), not a script or ARM executable.
        std::ifstream in(path, std::ios::binary);
        std::array<unsigned char, 64> h{};
        if (!in.read(reinterpret_cast<char*>(h.data()), h.size()) || h[0] != 'M' || h[1] != 'Z') return false;
        const uint32_t offset = uint32_t(h[60]) | uint32_t(h[61]) << 8 | uint32_t(h[62]) << 16 | uint32_t(h[63]) << 24;
        if (offset < 64 || offset > (1u << 20)) return false;
        in.seekg(offset);
        std::array<unsigned char, 6> pe{};
        return bool(in.read(reinterpret_cast<char*>(pe.data()), pe.size())) &&
               pe == std::array<unsigned char, 6>{'P','E',0,0,0x64,0x86};
    }
}
