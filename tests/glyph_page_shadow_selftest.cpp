// A private-use glyph (a resource pack icon) is drawn in its own colours, so the text colour must not tint it.
// Its shadow and outline still have to be dark: a shadow drawn at full brightness shows as a second white copy of
// the icon one pixel down and to the right.
#include "client/systems/text/McFont.hpp"
#include "client/ui/draw/Text.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
    struct Capture : perlin::ui::draw::TextSink {
        struct Drawn {
            float x, y;
            uint32_t color;
        };
        std::vector<Drawn> quads;
        int Device() const override {
            return 1;
        }
        uint32_t Texture(const std::string&) override {
            return 1;
        }
        void Quad(uint32_t, float x, float y, float, float, float, float, float, float,
                  uint32_t color) override {
            quads.push_back({x, y, color});
        }
        void Skewed(uint32_t, const float xy[8], const float[8], uint32_t color) override {
            quads.push_back({xy[0], xy[1], color});
        }
    };

    uint32_t Channel(uint32_t packed, int shift) {
        return (packed >> shift) & 0xFF;
    }

    bool Gray(uint32_t packed, uint32_t level) {
        return Channel(packed, 0) == level && Channel(packed, 8) == level && Channel(packed, 16) == level;
    }
}

int main() {
    using namespace perlin::ui;
    auto& font = McFont::Instance();
    font.UseBuiltin();
    std::vector<uint8_t> page(256 * 256 * 4, 0);
    const size_t pixel = (static_cast<size_t>(8) * 256 + 8) * 4;
    page[pixel] = page[pixel + 1] = page[pixel + 2] = page[pixel + 3] = 255;
    font.AddGlyphPage(0xf8, page, 256, 256);
    const std::string icon = "\xef\xa0\x80"; // U+F800

    draw::Face face;
    face.shadow = true;
    Capture shadowed;
    draw::EmitText(face, icon, 0, 7, draw::Color{255, 255, 255, 255}, shadowed);
    if (shadowed.quads.size() != 2) {
        std::cerr << "expected a shadow quad and a main quad, got " << shadowed.quads.size() << "\n";
        return 1;
    }
    const auto& shadow = shadowed.quads[0];
    const auto& main = shadowed.quads[1];
    if (!Gray(main.color, 255) || Channel(main.color, 24) != 255) {
        std::cerr << "the icon itself is not drawn in its own colours\n";
        return 1;
    }
    if (!Gray(shadow.color, 255 / 4) || Channel(shadow.color, 24) != 255) {
        std::cerr << "the icon's shadow is not a quarter as bright as the icon\n";
        return 1;
    }
    if (!(shadow.x > main.x && shadow.y > main.y)) {
        std::cerr << "the shadow is not below and to the right of the icon\n";
        return 1;
    }

    face.shadow = false;
    face.outline = true;
    Capture outlined;
    draw::EmitText(face, icon, 0, 7, draw::Color{255, 0, 0, 255}, outlined);
    if (outlined.quads.size() != 5) {
        std::cerr << "expected four outline quads and a main quad, got " << outlined.quads.size() << "\n";
        return 1;
    }
    for (size_t i = 0; i < 4; i++)
        if (!Gray(outlined.quads[i].color, 0)) {
            std::cerr << "an outline pass of the icon is not black\n";
            return 1;
        }
    if (!Gray(outlined.quads[4].color, 255)) {
        std::cerr << "a red text colour tinted the icon\n";
        return 1;
    }
    std::cout << "glyph page shadow ok\n";
    return 0;
}
