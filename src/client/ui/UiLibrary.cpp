#include "client/ui/JsonUi.hpp"
#include "client/systems/text/FormatColors.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::ui {
    namespace {
        void ApplyFormatColors(const Vars& globals) {
            static const std::pair<const char*, char> kMaterials[] = {
                {"minecoin_gold", 'g'}, {"quartz", 'h'}, {"iron", 'i'},     {"netherite", 'j'},
                {"redstone", 'm'},      {"copper", 'n'}, {"gold", 'p'},     {"emerald", 'q'},
                {"diamond", 's'},       {"lapis", 't'},  {"amethyst", 'u'}, {"resin", 'v'}};
            const auto rgbOf = [](const json::Value& v, uint32_t& out) {
                if (!v.IsArray() || v.ArrayOrEmpty().size() < 3)
                    return false;
                float c[3];
                bool bytes = false;
                for (int i = 0; i < 3; i++) {
                    if (!v.ArrayOrEmpty()[i].IsNumber())
                        return false;
                    c[i] = static_cast<float>(v.ArrayOrEmpty()[i].NumberOr());
                    bytes = bytes || c[i] > 1.0f;
                }
                out = 0;
                for (int i = 0; i < 3; i++) {
                    const float n = bytes ? c[i] : c[i] * 255.0f;
                    out = (out << 8) | static_cast<uint32_t>(std::clamp(std::lround(n), 0L, 255L));
                }
                return true;
            };
            std::vector<std::pair<char, uint32_t>> colors;
            uint32_t rgb = 0;
            for (const char* codes = "0123456789abcdefghijmnpqstuv"; *codes; codes++) {
                const auto it = globals.find(std::string("$") + *codes + "_color_format");
                if (it != globals.end() && rgbOf(it->second, rgb))
                    colors.emplace_back(*codes, rgb);
            }
            for (const auto& [name, code] : kMaterials) {
                const auto it = globals.find(std::string("$material_") + name + "_color");
                if (it != globals.end() && rgbOf(it->second, rgb))
                    colors.emplace_back(code, rgb);
            }
            SetFormatColorOverrides(colors);
        }
    }

    UiLibrary::UiLibrary() {
        SetGlobalsObserver(ApplyFormatColors);
    }

    void UiLibrary::PreservePackHud(bool preserve) {
        SetDefinitionFilter([preserve](std::string_view ns, std::string_view file, std::string_view name) {
            return !preserve || ns != "hud" || file != "_perlin_java.json" || name != "hud_title_text";
        });
    }

    void UiLibrary::DeferFormatColors() {
        SetGlobalsObserver({});
    }

    void UiLibrary::PublishFormatColors() {
        ApplyFormatColors(GlobalVariables());
        SetGlobalsObserver(ApplyFormatColors);
    }
}
