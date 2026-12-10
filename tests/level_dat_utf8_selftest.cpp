#include "util/NbtLE.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>

int main() {
    namespace fs = std::filesystem;
    using namespace perlin::nbtle;
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path directory = fs::temp_directory_path() / ("perlin-leveldat-" + std::to_string(suffix));
    fs::create_directories(directory);
    struct Cleanup {
        fs::path directory;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(directory, ec);
        }
    } cleanup{directory};
    for (const fs::path& filename : {fs::path("level.dat"), fs::path(u8"\u4e16\u754c-\u00e9-level.dat")}) {
        const fs::path file = directory / filename;
        const std::u8string utf8 = file.u8string();
        const std::string path(utf8.begin(), utf8.end());
        Tag original;
        original.type = Compound;
        original.SetString("LevelName", "Perlin test world");
        Tag decoded;
        uint32_t version = 0;
        if (!WriteLevelDat(path, original, 10) || !fs::exists(file) ||
            !ReadLevelDat(path, decoded, version) || version != 10 ||
            decoded.Str("LevelName") != "Perlin test world") {
            std::cerr << "level.dat round trip failed\n";
            return 1;
        }
    }
    std::cout << "level.dat ASCII and UTF-8 path round trips passed\n";
}
