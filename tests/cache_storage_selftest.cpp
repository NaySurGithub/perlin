#include "client/systems/storage/CacheStorage.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
namespace fs = std::filesystem;
using namespace perlin::storage;
static void Check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        std::exit(1);
    }
}
static void Put(const fs::path& p, size_t n) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << std::string(n, 'x');
    Check(bool(f), "fixture write");
}
int main() {
    const auto root = fs::temp_directory_path() /
                      ("perlin-storage-test-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Put(root / "server_packs/a.zip", 1024);
    Put(root / "server_packs/b.zip", 10);
    Put(root / "server_packs_extracted/a/file.json", 321);
    Put(root / "cache/chunk_blobs.bin", 64);
    Put(root / "featured/list.json", 20);
    Put(root / "singleplayer/worlds/world/level.dat", 512);
    Put(root / "mods/custom.wasm", 128);
    Put(root / "texturepacks/pack.zip", 128);
    Put(root / "accounts.json", 128);
    auto inv = Scan(root);
    Check(inv.entries.size() == 5 && !inv.incomplete, "inventory only known caches");
    uint64_t bytes = 0;
    for (const auto& e : inv.entries)
        bytes += e.bytes;
    Check(bytes == 1439, "recursive sizes");
    Check(Size(1024) == "1.0 KiB" && Size(0) == "0 B", "human sizes");
    for (auto key :
         {"../accounts.json", "cache/../accounts.json", "cache/..", "cache/", "cache/x/y", "cache/x\\y",
          "cache/C:bad", "mods/custom.wasm", "cache/.. ", "cache/a\nb", "cache/foo.", "server_packs"})
        Check(!ValidKey(key), key);
    Check(!WritePending(root, {"mods/custom.wasm"}), "reject unsafe journal");
    Check(WritePending(root, {"server_packs/a.zip", "server_packs_extracted/a", "cache/chunk_blobs.bin"}),
          "schedule selected");
    Check(fs::exists(root / "server_packs/a.zip"), "no deletion before restart");
    Check(ReadPending(root).size() == 3, "persist pending");
    Check(WritePending(root, {"server_packs/a.zip", "server_packs_extracted/a", "cache/chunk_blobs.bin"}),
          "replace journal");
    auto applied = ApplyPending(root);
    Check(applied.removed == 3 && applied.failed == 0 && applied.journalSaved, "startup cleanup");
    Check(!fs::exists(root / "server_packs/a.zip") && fs::exists(root / "server_packs/b.zip"),
          "individual choice preserved");
    Check(fs::exists(root / "singleplayer/worlds/world/level.dat") && fs::exists(root / "accounts.json") &&
              fs::exists(root / "mods/custom.wasm") && fs::exists(root / "texturepacks/pack.zip"),
          "protected data preserved");
    Check(ReadPending(root).empty(), "journal consumed");
    Check(WritePending(root, {"featured/list.json"}) && WritePending(root, {}), "cancel");
    Check(ApplyPending(root).removed == 0 && fs::exists(root / "featured/list.json"), "cancel retains data");
    std::error_code ec;
    fs::create_directory_symlink(root / "singleplayer/worlds", root / "cache/escape", ec);
    if (!ec) {
        Check(Scan(root).incomplete, "symlink excluded");
        Check(WritePending(root, {"cache/escape"}), "schedule link key");
        auto r = ApplyPending(root);
        Check(r.removed == 0 && r.failed == 1, "refuse link");
        Check(fs::exists(root / "singleplayer/worlds/world/level.dat"), "link target intact");
        Check(WritePending(root, {}), "cancel failed link");
        fs::remove(root / "cache/escape");
    }
    fs::remove_all(root);
    std::cout
        << "cache_storage_selftest passed (sizes, selective cleanup, journal, cancellation, traversal, protected files and link refusal)\n";
}
