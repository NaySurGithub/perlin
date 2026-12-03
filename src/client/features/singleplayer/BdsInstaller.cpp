#include "client/features/singleplayer/BdsInstaller.hpp"

#ifdef PERLIN_BDS_PROCESS
#include "client/features/singleplayer/BdsInstallInternal.hpp"
#include "network/Transport.hpp"
#include <openssl/evp.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace perlin::bds {
    static_assert(kRelease.protocol == kBedrockProtocol,
                  "Update the pinned BDS archives and hashes for the new client protocol");
    namespace detail {
        bool IsLink(const fs::path& path) {
#if defined(_WIN32)
            const auto attrs = GetFileAttributesW(path.c_str());
            return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
            std::error_code ec;
            return fs::is_symlink(fs::symlink_status(path, ec));
#endif
        }
        bool Directory(const fs::path& dir) {
            if (IsLink(dir)) return false;
            std::error_code ec;
            if (fs::is_directory(dir, ec)) return true;
            ec.clear();
            return fs::create_directory(dir, ec) && !ec;
        }
        // Only walk known relative components; never follow symlinks/junctions
        // from an existing singleplayer tree into some other user directory.
        bool Parents(const fs::path& root, const fs::path& relative, bool create) {
            fs::path dir = root;
            for (const auto& component : relative.parent_path()) {
                dir /= component;
                if (IsLink(dir)) return false;
                if (create) {
                    if (!Directory(dir)) return false;
                } else if (!fs::is_directory(dir)) return false;
            }
            return true;
        }
        bool Replace(const fs::path& from, const fs::path& to) {
            if (IsLink(from) || IsLink(to)) return false;
#if defined(_WIN32)
            return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
            std::error_code ec;
            fs::rename(from, to, ec);
            return !ec;
#endif
        }
    }
    using detail::IsLink;
    using detail::Directory;
    using detail::Parents;
    using detail::Replace;
    namespace {
        constexpr auto kCache = ".bds-cache";
        constexpr auto kManifest = "installed.txt";
        constexpr auto kHighWater = "highest-version.txt";
        constexpr auto kStaging = "staging";
        struct FileRecord { uint64_t size; std::string hash; };
        using Files = std::map<std::string, FileRecord>;
        struct Manifest { std::string key, hash; Files files; };

        bool WriteText(const fs::path& path, const std::string& value) {
            auto temp = path; temp += ".tmp";
            if (IsLink(path) || IsLink(temp)) return false;
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << value;
            out.close();
            if (out && Replace(temp, path)) return true;
            std::error_code ec; fs::remove(temp, ec);
            return false;
        }
        bool HashText(std::string_view s) {
            return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
        }
        Manifest ReadManifest(const fs::path& path) {
            Manifest m;
            if (IsLink(path)) return {};
            std::ifstream in(path, std::ios::binary);
            if (!std::getline(in, m.key) || !std::getline(in, m.hash) || !HashText(m.hash)) return {};
            std::string line;
            while (std::getline(in, line)) {
                if (m.files.size() >= kMaxEntries || line.size() > 1200) return {};
                const auto a = line.find('\t'), b = line.find('\t', a == std::string::npos ? a : a + 1);
                if (a == std::string::npos || b == std::string::npos) return {};
                uint64_t size = 0;
                auto [p, e] = std::from_chars(line.data(), line.data() + a, size);
                const auto hash = line.substr(a + 1, b - a - 1), name = line.substr(b + 1);
                const auto rel = ArchivePath(name);
                if (e != std::errc{} || p != line.data() + a || !HashText(hash) || !rel ||
                    ProtectedTree(*rel) || MutableConfig(*rel) || !m.files.emplace(name, FileRecord{size, hash}).second)
                    return {};
            }
            return in.eof() ? m : Manifest{};
        }
        std::string ManifestText(const Manifest& m) {
            std::string result = m.key + "\n" + m.hash + "\n";
            for (const auto& [name, record] : m.files)
                result += std::to_string(record.size) + "\t" + record.hash + "\t" + name + "\n";
            return result;
        }
        bool Installed(const fs::path& root, const Release& release, const std::atomic<bool>& cancelled) {
            const auto m = ReadManifest(root / kCache / kManifest);
            if (m.key != release.Key() || m.hash != release.sha256 || m.files.empty()) return false;
            for (const auto& [name, record] : m.files) {
                if (cancelled) return false;
                const auto rel = ArchivePath(name);
                if (!rel || !Parents(root, *rel, false) || IsLink(root / *rel)) return false;
                std::error_code ec;
                if (!fs::is_regular_file(root / *rel, ec) || fs::file_size(root / *rel, ec) != record.size || ec) return false;
            }
            const auto exe = m.files.find(std::string(release.executable));
            const auto path = root / fs::path(release.executable);
            return exe != m.files.end() && ValidExecutable(path, release) && Sha256File(path, cancelled) == exe->second.hash;
        }
        struct StageCleanup {
            fs::path path;
            ~StageCleanup() { std::error_code ec; fs::remove_all(path, ec); }
        };
    }

    InstallLease::~InstallLease() {
#if defined(_WIN32)
        if (handle) CloseHandle(static_cast<HANDLE>(handle));
#else
        if (fd >= 0) { flock(fd, LOCK_UN); close(fd); }
#endif
    }
    std::unique_ptr<InstallLease> InstallLease::Acquire(const fs::path& root, std::string& error) {
        std::error_code ec;
        fs::create_directories(root, ec);
        if (ec || IsLink(root) || !Directory(root / kCache)) { error = "Cannot create a safe BDS cache directory."; return {}; }
        const auto path = root / kCache / "runtime.lock";
        if (IsLink(path)) { error = "Unsafe BDS runtime lock path."; return {}; }
        auto lease = std::unique_ptr<InstallLease>(new InstallLease);
#if defined(_WIN32)
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h != INVALID_HANDLE_VALUE) { lease->handle = h; return lease; }
#else
        lease->fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lease->fd >= 0 && flock(lease->fd, LOCK_EX | LOCK_NB) == 0) return lease;
#endif
        error = "Another Perlin instance is using the BDS installation, or the cache is not writable.";
        return {};
    }
    std::string Sha256File(const fs::path& file, const std::atomic<bool>& cancelled) {
        if (IsLink(file)) return {};
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1) return {};
        std::array<char, 128 * 1024> buffer{};
        while (!cancelled && in) {
            in.read(buffer.data(), buffer.size());
            if (in.gcount() && EVP_DigestUpdate(ctx.get(), buffer.data(), static_cast<size_t>(in.gcount())) != 1) return {};
        }
        if (cancelled || !in.eof() || in.bad()) return {};
        std::array<unsigned char, EVP_MAX_MD_SIZE> bytes{};
        unsigned size = 0;
        if (EVP_DigestFinal_ex(ctx.get(), bytes.data(), &size) != 1 || size != 32) return {};
        std::string hex;
        for (unsigned i = 0; i < size; ++i) {
            constexpr char digits[] = "0123456789abcdef";
            hex += digits[bytes[i] >> 4]; hex += digits[bytes[i] & 15];
        }
        return hex;
    }
    bool Activate(const fs::path& root, const fs::path& stage, const Release& release,
                  const std::atomic<bool>& cancelled, const InstallProgress& progress, std::string& error) {
        const auto cache = root / kCache;
        const auto old = ReadManifest(cache / kManifest);
        Manifest next{release.Key(), std::string(release.sha256), {}};
        std::vector<fs::path> files;
        if (!ValidExecutable(stage / fs::path(release.executable), release)) { error = "Invalid staged BDS executable."; return false; }
        // Fully validate staged files and target paths before touching the active install.
        for (const auto& entry : fs::recursive_directory_iterator(stage)) {
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            const auto rel = entry.path().lexically_relative(stage);
            const auto utf8 = rel.generic_u8string();
            const std::string name(utf8.begin(), utf8.end());
            if (IsLink(entry.path()) || !ArchivePath(name) || ProtectedTree(rel)) { error = "Unsafe staged BDS file."; return false; }
            if (entry.is_directory()) continue;
            if (!entry.is_regular_file() || !Parents(root, rel, true) || IsLink(root / rel) ||
                (fs::exists(root / rel) && !fs::is_regular_file(root / rel))) { error = "BDS install conflicts with a local file or directory."; return false; }
            if (!MutableConfig(rel)) {
                auto hash = Sha256File(entry.path(), cancelled);
                if (hash.empty()) { error = "Cannot verify staged BDS file."; return false; }
                next.files.emplace(name, FileRecord{entry.file_size(), std::move(hash)});
            }
            files.push_back(rel);
        }
        if (cancelled) { error = "BDS installation cancelled."; return false; }
        // Invalidate readiness before the overlay; after a crash/retry the verified
        // archive is reused. Persist the manifest until successful activation so
        // stale, unmodified stock files can still be identified on retry.
        if (!WriteText(cache / "installing.txt", release.Key() + "\n")) { error = "Cannot mark BDS install in progress."; return false; }
        size_t done = 0;
        for (const auto& rel : files) {
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            const auto dest = root / rel;
            if (!(MutableConfig(rel) && fs::exists(dest)) && !Replace(stage / rel, dest)) {
                error = "Cannot activate BDS files (check disk permissions and close other servers)."; return false;
            }
            if (++done % 32 == 0) progress("Installing BDS files...", 0.89f + 0.09f * float(done) / float(files.size()));
        }
        // Remove only files demonstrably unchanged from the old stock archive;
        // leave custom packs, changed files, worlds, keys and configs alone.
        std::set<std::string> newNames;
        for (const auto& [name, record] : next.files) newNames.insert(Lower(name));
        for (const auto& [name, record] : old.files) {
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            if (newNames.contains(Lower(name))) continue;
            const auto rel = ArchivePath(name);
            if (!rel || !Parents(root, *rel, false) || IsLink(root / *rel)) continue;
            if (Sha256File(root / *rel, cancelled) == record.hash) {
                std::error_code ec; fs::remove(root / *rel, ec);
                if (ec) { error = "Cannot remove obsolete stock BDS file."; return false; }
            }
        }
        if (cancelled) { error = "BDS installation cancelled."; return false; }
        if (!WriteText(cache / kManifest, ManifestText(next))) { error = "Cannot commit BDS installation metadata."; return false; }
        std::error_code ec;
        fs::remove(cache / "installing.txt", ec);
        if (ec) { error = "Cannot finalize BDS installation."; return false; }
        return true;
    }
    bool detail::EnsureRelease(const fs::path& root, const Release& release, const std::atomic<bool>& cancelled,
                         const InstallProgress& progress, std::string& error) {
        try {
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            const auto cache = root / kCache;
            if (!Directory(cache)) { error = "Cannot create BDS installation cache."; return false; }
            std::string highest;
            if (IsLink(cache / kHighWater)) { error = "Unsafe BDS version metadata."; return false; }
            if (fs::exists(cache / kHighWater)) {
                std::ifstream in(cache / kHighWater);
                if (!std::getline(in, highest) || !VersionParts(highest)) { error = "Invalid BDS version metadata."; return false; }
            }
            if (!CanUpgrade(highest, release.version)) {
                error = "This Perlin build would downgrade BDS. Update Perlin or restore a compatible world backup."; return false;
            }
            progress("Checking installed BDS " + std::string(release.version) + "...", -1.0f);
            if (!fs::exists(cache / "installing.txt") && Installed(root, release, cancelled)) {
                if (cancelled) { error = "BDS installation cancelled."; return false; }
                if (highest != release.version && !WriteText(cache / kHighWater, std::string(release.version) + "\n")) {
                    error = "Cannot record BDS version."; return false;
                }
                return true;
            }
            const auto archive = cache / (release.Key() + ".zip");
            if (IsLink(archive)) { error = "Unsafe BDS archive cache path."; return false; }
            if (!fs::exists(archive) || fs::file_size(archive) > kMaxArchive || Sha256File(archive, cancelled) != release.sha256) {
                if (cancelled) { error = "BDS installation cancelled."; return false; }
                if (!detail::Download(release, archive, cancelled, progress, error)) return false;
                if (Sha256File(archive, cancelled) != release.sha256) {
                    error = cancelled ? "BDS installation cancelled." : "Downloaded BDS archive failed verification."; return false;
                }
            }
            const auto stage = cache / kStaging;
            if (IsLink(stage)) { error = "Unsafe BDS staging directory."; return false; }
            std::error_code ec;
            fs::remove_all(stage, ec);
            if (ec) { error = "Cannot clear interrupted BDS staging directory."; return false; }
            StageCleanup cleanup{stage};
            progress("Extracting verified BDS archive...", 0.68f);
            if (!ExtractArchive(archive, stage, release, cancelled, progress, error) ||
                !Activate(root, stage, release, cancelled, progress, error)) return false;
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            if (!WriteText(cache / kHighWater, std::string(release.version) + "\n")) { error = "Cannot record BDS version."; return false; }
            progress("BDS installed. Starting server...", 1.0f);
            return true;
        } catch (const std::exception& e) { error = std::string("BDS installation failed: ") + e.what(); return false; }
    }
    bool EnsureInstalled(const fs::path& root, const std::atomic<bool>& cancelled,
                         const InstallProgress& progress, std::string& error) {
        return detail::EnsureRelease(root, kRelease, cancelled, progress, error);
    }

}
#else
namespace perlin::bds {
    InstallLease::~InstallLease() = default;
    std::unique_ptr<InstallLease> InstallLease::Acquire(const fs::path&, std::string& error) {
        error = "BDS is unavailable on this platform."; return {};
    }
    bool EnsureInstalled(const fs::path&, const std::atomic<bool>&, const InstallProgress&, std::string& error) {
        error = "BDS is unavailable on this platform."; return false;
    }
}
#endif
