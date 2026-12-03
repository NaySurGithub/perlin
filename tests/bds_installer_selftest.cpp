#include "client/features/singleplayer/BdsInstallInternal.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <iostream>
#include <fstream>
#ifndef PERLIN_BDS_CORE_ONLY
#include <miniz.h>
#endif

#ifdef PERLIN_BDS_PROCESS
using namespace perlin::bds;
namespace {
    fs::path sourceArchive;
    int downloads = 0;
    void Write(const fs::path& p, std::string_view contents) {
        fs::create_directories(p.parent_path());
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(contents.data(), contents.size());
        out.close(); assert(out);
    }
    std::string Read(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }
    std::string Executable() {
        std::string bin(128, '\0');
        if (kRelease.platform == "linux") {
            bin[0] = '\x7f'; bin[1] = 'E'; bin[2] = 'L'; bin[3] = 'F';
            bin[4] = 2; bin[5] = 1; bin[6] = 1; bin[16] = 3; bin[18] = 62;
        } else {
            bin[0] = 'M'; bin[1] = 'Z'; bin[60] = 64; bin[64] = 'P'; bin[65] = 'E'; bin[68] = 0x64; bin[69] = char(0x86);
        }
        return bin;
    }
    void Stage(const fs::path& stage, bool old) {
        const auto exe = stage / fs::path(kRelease.executable);
        Write(exe, Executable());
#if !defined(_WIN32)
        fs::permissions(exe, fs::perms::owner_exec, fs::perm_options::add);
#endif
        Write(stage / "server.properties", "default settings");
        Write(stage / "allowlist.json", "[]");
        Write(stage / "resource_packs" / "vanilla" / "manifest.json", old ? "old" : "new");
        if (old) {
            Write(stage / "obsolete.txt", "obsolete");
            Write(stage / "customized.txt", "original");
        }
    }
#ifndef PERLIN_BDS_CORE_ONLY
    void Archive(const fs::path& path, bool old, std::string_view hostile = {}) {
        mz_zip_archive zip{};
        assert(mz_zip_writer_init_heap(&zip, 0, 0));
        auto add = [&](const char* name, const std::string& data) {
            assert(mz_zip_writer_add_mem(&zip, name, data.data(), data.size(), MZ_DEFAULT_COMPRESSION));
        };
        const auto exe = Executable();
        add(std::string(kRelease.executable).c_str(), exe);
        add("server.properties", "default settings");
        add("allowlist.json", "[]");
        add("resource_packs/vanilla/manifest.json", old ? "old" : "new");
        add("worlds/keep/level.dat", "must never overwrite a world");
        if (old) { add("obsolete.txt", "obsolete"); add("customized.txt", "original"); }
        if (!hostile.empty()) add(std::string(hostile).c_str(), "unsafe");
        void* buf = nullptr; size_t size = 0;
        assert(mz_zip_writer_finalize_heap_archive(&zip, &buf, &size));
        assert(mz_zip_writer_end(&zip));
        Write(path, std::string_view(static_cast<char*>(buf), size));
        mz_free(buf);
    }
#endif
}
// CI uses the real miniz extractor with a synthetic archive, never downloads
// BDS or contacts the network. The local core-only test exercises filesystem
// activation, SHA-256, lock ownership, cancellation and installed-cache hits.
namespace perlin::bds::detail {
    bool Download(const Release&, const fs::path& target, const std::atomic<bool>& cancelled,
                  const InstallProgress&, std::string& error) {
        ++downloads;
        if (cancelled || sourceArchive.empty()) { error = "unexpected download"; return false; }
        fs::copy_file(sourceArchive, target, fs::copy_options::overwrite_existing);
        return true;
    }
}
#ifdef PERLIN_BDS_CORE_ONLY
namespace perlin::bds {
    bool ExtractArchive(const fs::path&, const fs::path&, const Release&, const std::atomic<bool>&,
                        const InstallProgress&, std::string& error) {
        error = "ZIP dependency not available in core-only test"; return false;
    }
}
#endif
int main() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto base = fs::temp_directory_path() / ("perlin-bds-test-" + std::to_string(now));
    struct Cleanup { fs::path path; ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); } } cleanup{base};
    const auto root = base / "singleplayer";
    const auto stage = base / "stage";
    std::atomic<bool> cancel{false};
    const InstallProgress report = [](const std::string&, float) {};
    std::string error;
    auto lease = InstallLease::Acquire(root, error);
    assert(lease);
    assert(!InstallLease::Acquire(root, error));
    const auto world = root / "worlds" / "keep" / "level.dat";
    Write(world, "real world data");
    Write(root / "allowlist.json", "custom allowlist");
    Write(root / "resource_packs" / "custom" / "manifest.json", "custom pack");
    Write(base / "hash.txt", "abc");
    assert(Sha256File(base / "hash.txt", cancel) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string hash1(64, 'a'), hash2(64, 'b');
    Release first{2225, "1.26.65.1", kRelease.platform, hash1, kRelease.executable};
    Release second{2225, "1.26.66.1", kRelease.platform, hash2, kRelease.executable};
#ifndef PERLIN_BDS_CORE_ONLY
    const auto archive1 = base / "first.zip";
    const auto archive2 = base / "second.zip";
    Archive(archive1, true); Archive(archive2, false);
    const auto actualHash1 = Sha256File(archive1, cancel), actualHash2 = Sha256File(archive2, cancel);
    first.sha256 = actualHash1; second.sha256 = actualHash2;
    sourceArchive = archive1;
    assert(detail::EnsureRelease(root, first, cancel, report, error));
    assert(downloads == 1);
#else
    Stage(stage, true);
    assert(Activate(root, stage, first, cancel, report, error));
    fs::remove_all(stage);
    assert(detail::EnsureRelease(root, first, cancel, report, error));
#endif
    const auto afterFirst = downloads;
    assert(detail::EnsureRelease(root, first, cancel, report, error));
    assert(downloads == afterFirst);
    assert(Read(world) == "real world data");
    assert(Read(root / "allowlist.json") == "custom allowlist");
    assert(Read(root / "resource_packs" / "custom" / "manifest.json") == "custom pack");
    assert(ValidExecutable(root / fs::path(kRelease.executable), kRelease));
    Write(root / "customized.txt", "user changed this file");
#ifndef PERLIN_BDS_CORE_ONLY
    sourceArchive = archive2;
    assert(detail::EnsureRelease(root, second, cancel, report, error));
    assert(downloads == afterFirst + 1);
#else
    Stage(stage, false);
    assert(Activate(root, stage, second, cancel, report, error));
    fs::remove_all(stage);
    assert(detail::EnsureRelease(root, second, cancel, report, error));
#endif
    assert(!fs::exists(root / "obsolete.txt"));
    assert(Read(root / "customized.txt") == "user changed this file");
    assert(Read(world) == "real world data");
    assert(Read(root / "resource_packs" / "vanilla" / "manifest.json") == "new");
    assert(!detail::EnsureRelease(root, first, cancel, report, error));
    assert(error.find("downgrade") != std::string::npos);
    cancel = true;
    assert(!detail::EnsureRelease(root, second, cancel, report, error));
    cancel = false;
#ifndef PERLIN_BDS_CORE_ONLY
    // Missing files are repaired from the already verified cached ZIP.
    const auto beforeRepair = downloads;
    fs::remove(root / "resource_packs" / "vanilla" / "manifest.json");
    sourceArchive.clear();
    assert(detail::EnsureRelease(root, second, cancel, report, error));
    assert(downloads == beforeRepair);
    assert(Read(root / "resource_packs" / "vanilla" / "manifest.json") == "new");
    // Reject path traversal and case aliases during extraction; no activation.
    for (auto hostile : {"../escape.txt", "RESOURCE_PACKS/VANILLA/MANIFEST.JSON", "C:/escape.txt"}) {
        const auto bad = base / "bad.zip";
        Archive(bad, false, hostile);
        assert(!ExtractArchive(bad, stage, second, cancel, report, error));
        fs::remove_all(stage);
    }
    assert(!fs::exists(base / "escape.txt"));
    // A wrong archive hash cannot activate anything even if the fetcher claims success.
    Release badPin{2225, "1.26.67.1", kRelease.platform, hash1, kRelease.executable};
    sourceArchive = archive2;
    assert(!detail::EnsureRelease(root, badPin, cancel, report, error));
    assert(Read(world) == "real world data");
#endif
#if !defined(_WIN32)
    // Never overlay a symlinked directory from the existing singleplayer tree.
    Stage(stage, false);
    const auto outside = base / "outside";
    Write(outside / "sentinel", "unchanged");
    fs::rename(root / "resource_packs", root / "saved-packs");
    fs::create_directory_symlink(outside, root / "resource_packs");
    assert(!Activate(root, stage, second, cancel, report, error));
    assert(Read(outside / "sentinel") == "unchanged");
    fs::remove(root / "resource_packs");
    fs::rename(root / "saved-packs", root / "resource_packs");
    fs::remove_all(stage);
#endif
    lease.reset();
    assert(InstallLease::Acquire(root, error));
    std::cout << "BDS installer selftest: ok\n";
}
#else
int main() { std::cout << "BDS installer unavailable on this platform\n"; }
#endif
