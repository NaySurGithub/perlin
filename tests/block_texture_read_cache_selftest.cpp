#include "client/systems/blocks/BlockTextureReadCache.hpp"
#include <iostream>
#include <fstream>
#include <chrono>
using namespace perlin;
int main() {
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() / ("perlin-texture-index-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { fs::path path; ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); } } cleanup{dir};
    fs::create_directories(dir / "textures");
    std::ofstream(dir / "textures" / "sheet.PNG").put('x');
    std::ofstream(dir / "textures" / "flat.texture_set.json").put('x');
    BlockTextureDirectoryIndex index;
    auto candidate = [&](std::string_view name) { return (dir / "textures" / name).string(); };
    if (!index.MaybeContains(candidate("sheet.png")) || !index.MaybeContains(candidate("flat.tga")))
        return 10;
    for (int i = 0; i < 10000; ++i)
        if (index.MaybeContains(candidate("missing" + std::to_string(i) + ".png")))
            return 11;
    if (index.MaybeContains((dir / "absent" / "file.png").string()))
        return 12;
    std::ofstream(dir / "textures" / "new.png").put('x');
    index.Clear();
    if (!index.MaybeContains(candidate("new.png")) || !index.MaybeContains(candidate("SHEET~1.PNG")))
        return 13;
    std::cout << "10000 absent texture candidates skipped; texture_set, case and generation invalidation checked\n";
    BlockTextureReadCache cache;
    Texture scratch;
    int decodes = 0;
    auto load = [&](const std::string& p, Texture& out) {
        ++decodes;
        if (p.find("missing") != std::string::npos)
            return false;
        out = Texture{256, 256, std::vector<unsigned char>(256 * 256 * 4)};
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const auto off = (y * 256 + x) * 4;
                out.pixels[off] = x;
                out.pixels[off + 1] = y;
                out.pixels[off + 3] = 255;
            }
        return true;
    };
    for (int i = 0; i < 256; ++i) {
        const auto* t =
            cache.Read(i % 2 ? "pack/textures/./sheet.png" : "pack/textures/sheet.png", scratch, load);
        if (!t)
            return 1;
        const int x = i % 16 * 16, y = i / 16 * 16;
        const float uv[4] = {x / 256.f, y / 256.f, (x + 16) / 256.f, (y + 16) / 256.f};
        auto c = CropBlockTexture(*t, uv);
        if (c.width != 16 || c.height != 16 || c.pixels[0] != x || c.pixels[1] != y || c.pixels.back() != 255)
            return 2;
        if (cache.Read("pack/textures/missing.png", scratch, load))
            return 3;
    }
    if (decodes != 2)
        return 4;
    cache.Clear();
    if (!cache.Read("pack/textures/sheet.png", scratch, load) || decodes != 3)
        return 5;
    // Preserve pack precedence and cache both resolutions and misses until a generation change.
    fs::create_directories(dir / "high" / "textures");
    fs::create_directories(dir / "low" / "textures");
    for (auto pack : {"high", "low"})
        std::ofstream(dir / pack / "textures" / "sheet.png").put('x');
    const std::vector<std::string> dirs{(dir / "high").string(), (dir / "low").string()};
    const std::vector<std::string> tries{"textures/sheet.tga", "textures/sheet.png"};
    int searches = 0;
    auto read = [&](const std::string& path) -> const Texture* {
        ++searches;
        if (path.find("high") != std::string::npos && path.ends_with("sheet.png"))
            return &scratch;
        return nullptr;
    };
    for (int i = 0; i < 256; ++i)
        if (index.Resolve("sheet", dirs, tries, read) != &scratch) return 14;
    if (searches != 256) return 15;
    // Missing path remains missing until invalidation, even if a new file arrives.
    const std::vector<std::string> missing{"textures/new.png"};
    if (index.Resolve("missing", dirs, missing, read)) return 16;
    std::ofstream(dir / "high" / "textures" / "new.png").put('x');
    auto newRead = [&](const std::string&) -> const Texture* { return &scratch; };
    if (index.Resolve("missing", dirs, missing, newRead)) return 17;
    index.Clear();
    if (index.Resolve("missing", dirs, missing, newRead) != &scratch) return 18;
    std::cout << "256 cells: 1 image decode, 1 missing-file probe; exact crops and invalidation passed\n";
}
