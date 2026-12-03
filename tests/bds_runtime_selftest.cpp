#include "client/features/singleplayer/BdsRuntime.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <iostream>

using namespace perlin::bds;

namespace {
    void WriteElf(const fs::path& path, ElfMachine machine, unsigned elfClass = 2, unsigned byteOrder = 1) {
        fs::create_directories(path.parent_path());
        const auto m = static_cast<uint16_t>(machine);
        const unsigned char h[20] = {0x7f, 'E', 'L', 'F', static_cast<unsigned char>(elfClass),
                                     static_cast<unsigned char>(byteOrder), 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                     3, 0, static_cast<unsigned char>(m & 255), static_cast<unsigned char>(m >> 8)};
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(h), sizeof h);
        out.close();
        assert(out);
        fs::permissions(path, fs::perms::owner_all, fs::perm_options::add);
    }
}
int main() {
    const auto dir = fs::temp_directory_path() / ("perlin-bds-runtime-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code ec; fs::remove_all(p, ec); } } cleanup{dir};
    const auto app = dir / "Perlin install";
    const auto root = dir / "world data";
    const auto external = dir / "system";
    const auto packaged = app / "bds-runtime" / "box64";
    const auto local = root / "box64";
    const auto system = external / "box64";
    WriteElf(local, ElfMachine::AArch64);
    WriteElf(system, ElfMachine::AArch64);
    auto r = ResolveBox64(app, root, external.string(), ElfMachine::AArch64);
    assert(r.error.empty() && !r.bundled && r.executable == local);
    WriteElf(packaged, ElfMachine::AArch64);
    r = ResolveBox64(app, root, external.string(), ElfMachine::AArch64);
    assert(r.error.empty() && r.bundled && r.executable == packaged);
    assert(r.guestLibraries == app / "bds-runtime" / "guest-libs");
    assert(GuestLibraryPath(root, r.guestLibraries, "/other") ==
           root.string() + ":" + (root / "guest-libs").string() + ":" + r.guestLibraries.string() + ":/other");
    assert(GuestLibraryPath(root, {}) == root.string() + ":" + (root / "guest-libs").string());
    assert(ReadElfMachine(packaged) == ElfMachine::AArch64);
    WriteElf(packaged, ElfMachine::X86_64);
    assert(!ResolveBox64(app, root, external.string(), ElfMachine::AArch64).error.empty());
    WriteElf(packaged, ElfMachine::AArch64, 1);
    assert(ReadElfMachine(packaged) == ElfMachine::Invalid);
    assert(!ResolveBox64(app, root, external.string(), ElfMachine::AArch64).error.empty());
    WriteElf(packaged, ElfMachine::AArch64, 2, 2);
    assert(ReadElfMachine(packaged) == ElfMachine::Invalid);
    fs::remove(packaged);
    fs::remove(local);
    r = ResolveBox64(app, root, ":relative:" + external.string(), ElfMachine::AArch64);
    assert(r.error.empty() && r.executable == system && !r.bundled);
    assert(!ResolveBox64(app, root, ":relative:", ElfMachine::AArch64).error.empty());
    for (const auto m : {ElfMachine::RiscV, ElfMachine::LoongArch}) {
        WriteElf(packaged, m);
        assert(ResolveBox64(app, root, {}, m).bundled);
    }
    fs::remove(packaged);
    std::ofstream(packaged) << "not an ELF";
    assert(!ResolveBox64(app, root, external.string(), ElfMachine::AArch64).error.empty());
#if !defined(_WIN32)
    WriteElf(packaged, ElfMachine::AArch64);
    fs::permissions(packaged, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    assert(!ResolveBox64(app, root, external.string(), ElfMachine::AArch64).error.empty());
#endif
    std::cout << "BDS runtime selftest: ok\n";
}
