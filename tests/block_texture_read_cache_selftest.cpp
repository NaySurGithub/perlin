#include "client/systems/blocks/BlockTextureReadCache.hpp"
#include <iostream>
using namespace perlin;
int main() {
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
    std::cout << "256 cells: 1 image decode, 1 missing-file probe; exact crops and invalidation passed\n";
}
