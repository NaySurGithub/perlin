#include "client/systems/storage/CacheStorage.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
namespace fs = std::filesystem;
using namespace perlin;
static void Check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        std::exit(1);
    }
}
static void Put(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << s;
    Check(bool(f), "write fixture");
}
int main(int argc, char** argv) {
    Check(argc == 2, "fixture directory supplied");
    const fs::path fixture = argv[1];
    const auto root = fs::temp_directory_path() /
                      ("perlin-pack-metadata-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "server_packs");
    fs::copy_file(fixture / "fixture.mcpack", root / "server_packs/opaque.mcpack");
    const auto folder = root / "server_packs_extracted/opaque/wrapper";
    fs::create_directories(folder / "texts");
    fs::copy_file(fixture / "manifest.json", folder / "manifest.json");
    fs::copy_file(fixture / "pack_icon.png", folder / "pack_icon.png");
    Put(folder / "texts/en_US.lang", "pack.name=Extracted example\npack.description=Extracted description\n");
    Put(root / "server_packs_extracted/broken/manifest.json", "not JSON");
    Put(root / "cache/chunks.bin", "12345");
    Put(root / "texturepacks/protected/manifest.json", "personal pack");
    auto inv = storage::ScanWithPackMetadata(root, "es_ES");
    Check(inv.entries.size() == 4, "only allowed cache roots");
    for (const auto& e : inv.entries) {
        if (e.key == "server_packs/opaque.mcpack") {
            Check(e.pack.hasManifest && e.pack.name == "Paquete de ejemplo" &&
                      e.pack.description == "Resource pack description",
                  "archive manifest and locale fallback");
            Check(e.pack.version == "1.2.3" && e.pack.uuid == "11111111-2222-4333-8444-555555555555",
                  "version and UUID");
            Check(e.pack.hasIcon && e.pack.icon.width == 64 && e.pack.icon.height == 64 &&
                      e.pack.icon.pixels.size() == 64 * 64 * 4,
                  "archive icon decoded and resized");
        } else if (e.key == "server_packs_extracted/opaque") {
            Check(e.pack.hasManifest && e.pack.name == "Extracted example" && e.pack.hasIcon,
                  "wrapped folder manifest and icon");
        } else if (e.key == "server_packs_extracted/broken")
            Check(!e.pack.hasManifest && !e.pack.hasIcon, "invalid manifest falls back safely");
        else
            Check(!e.isPack, "generated cache stays a cache entry");
    }
    Check(storage::WritePending(root, {"server_packs/opaque.mcpack"}), "delete by physical path");
    Check(storage::ApplyPending(root).removed == 1 && fs::exists(folder) &&
              fs::exists(root / "texturepacks/protected"),
          "metadata never changes deletion target");
    fs::remove_all(root);
    std::cout << "storage_pack_metadata_selftest passed\n";
}
