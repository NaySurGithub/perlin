#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace perlin::bds {
    namespace fs = std::filesystem;
    enum class ElfMachine : uint16_t { Invalid = 0, X86_64 = 62, AArch64 = 183, RiscV = 243, LoongArch = 258 };

    // Reject 32-bit, foreign-architecture, script and non-executable ELF files
    // before SDL starts a child. The loader still performs full ELF validation.
    inline ElfMachine ReadElfMachine(const fs::path& path) {
        std::array<unsigned char, 20> h{};
        std::ifstream in(path, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(h.data()), static_cast<std::streamsize>(h.size())))
            return ElfMachine::Invalid;
        if (h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F' ||
            h[4] != 2 || h[5] != 1 || h[6] != 1 || (h[16] != 2 && h[16] != 3) || h[17] != 0)
            return ElfMachine::Invalid;
        return static_cast<ElfMachine>(static_cast<uint16_t>(h[18]) | (static_cast<uint16_t>(h[19]) << 8));
    }

    inline bool IsRegular(const fs::path& path) {
        std::error_code ec;
        return fs::is_regular_file(path, ec);
    }

    inline bool IsExecutable(const fs::path& path) {
        std::error_code ec;
        const auto st = fs::status(path, ec);
        constexpr auto x = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
        return !ec && fs::is_regular_file(st) && (st.permissions() & x) != fs::perms::none;
    }

    struct Runtime {
        fs::path executable;
        fs::path guestLibraries;
        bool bundled = false;
        std::string error;
    };

    inline Runtime ResolveBox64(const fs::path& app, const fs::path& worldRoot,
                                std::string_view path, ElfMachine machine) {
        Runtime r;
        if (!app.empty() && app.is_absolute()) {
            const auto runtime = app / "bds-runtime";
            const auto candidate = runtime / "box64";
            std::error_code ec;
            const auto st = fs::symlink_status(candidate, ec);
            // If the packaged runtime exists but is damaged, report the problem
            // instead of accidentally running an unrelated PATH executable.
            if (fs::exists(st) || (ec && ec != std::errc::no_such_file_or_directory)) {
                if (!IsExecutable(candidate) || ReadElfMachine(candidate) != machine) {
                    r.error = "Perlin's bundled Box64 is damaged or for the wrong CPU. Reinstall the correct Perlin package.";
                    return r;
                }
                if (runtime.string().find(':') != std::string::npos) {
                    r.error = "Perlin's install folder cannot contain a colon when using Box64.";
                    return r;
                }
                r.executable = candidate;
                r.guestLibraries = runtime / "guest-libs";
                r.bundled = true;
                return r;
            }
        }
        // Explicit developer/user installations remain supported for builds
        // configured with PERLIN_BUNDLE_BOX64=OFF. Ignore relative PATH entries.
        if (worldRoot.is_absolute()) {
            const auto local = worldRoot / "box64";
            if (IsExecutable(local) && ReadElfMachine(local) == machine) {
                r.executable = local;
                return r;
            }
        }
        while (!path.empty()) {
            const auto end = path.find(':');
            const fs::path dir{std::string(path.substr(0, end))};
            if (dir.is_absolute()) {
                const auto candidate = dir / "box64";
                if (IsExecutable(candidate) && ReadElfMachine(candidate) == machine) {
                    r.executable = candidate;
                    return r;
                }
            }
            if (end == std::string_view::npos) break;
            path.remove_prefix(end + 1);
        }
        r.error = "No compatible Box64 runtime found. Install the correct Perlin Linux package or select Perlite.";
        return r;
    }

    inline std::string GuestLibraryPath(const fs::path& root, const fs::path& packaged,
                                        std::string_view inherited = {}) {
        // Box64 loads these as guest libraries. Do not add them to the native
        // LD_LIBRARY_PATH or Perlin's own loader environment.
        std::string result;
        const auto append = [&](const fs::path& p) {
            if (p.empty()) return;
            const auto s = p.string();
            if (s.find(':') != std::string::npos) return;
            if (!result.empty()) result += ':';
            result += s;
        };
        append(root);
        append(root / "guest-libs");
        append(packaged);
        if (!inherited.empty()) {
            if (!result.empty()) result += ':';
            result += inherited;
        }
        return result;
    }
}
