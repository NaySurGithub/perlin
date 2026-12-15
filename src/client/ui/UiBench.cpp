#include "client/ui/HudData.hpp"
#include "client/ui/JsonUi.hpp"

#include <chrono>
#include <cstdio>
#include <string>

namespace perlin {
    int RunUiBench(const std::string& resourcePack, int rounds) {
        using Clock = std::chrono::steady_clock;
        const auto ms = [](Clock::time_point a) {
            return std::chrono::duration<double, std::milli>(Clock::now() - a).count();
        };
        rounds = std::max(1, rounds);
        double scanMs = 0, buildMs = 0, layoutMs = 0, cachedMs = 0;
        constexpr int frames = 120;
        size_t nodes = 0, files = 0;
        for (int r = 0; r < rounds; r++) {
            ui::UiLibrary library;
            library.SetRoots({resourcePack + "/ui"});
            auto t = Clock::now();
            if (!library.Scan()) {
                std::printf("[uibench] no ui under %s\n", resourcePack.c_str());
                return 1;
            }
            scanMs += ms(t);
            t = Clock::now();
            ui::BuildReport report;
            auto tree = ui::BuildTree(library, "hud.hud_screen", ui::EngineRootVariables(), report);
            buildMs += ms(t);
            if (!tree) {
                std::printf("[uibench] hud.hud_screen could not be built\n");
                return 1;
            }
            nodes = report.nodes;
            files = library.FileCount();
            // Exercise the live HUD evaluator separately from parse/compile cost.
            // Synthetic host metrics keep the benchmark independent of the GPU.
            ui::HudState hud;
            hud.guiW = 640;
            hud.guiH = 360;
            ui::HudData data(hud);
            ui::UiServices services;
            services.textWidth = [](const std::string& text, float scale, ui::FontKind) {
                return static_cast<float>(text.size()) * 6.f * scale;
            };
            services.lineHeight = [](float scale, ui::FontKind) { return 9.f * scale; };
            services.resolveFont = [](ui::FontKind font) { return font; };
            auto warmup = ui::EvaluateTree(*tree, data, services, hud.guiW, hud.guiH);
            t = Clock::now();
            for (int frame = 0; frame < frames; ++frame) {
                hud.tick = frame;
                hud.xpProgress = static_cast<float>(frame % 20) / 20.f;
                auto evaluated = ui::EvaluateTree(*tree, data, services, hud.guiW, hud.guiH);
                if (!evaluated) return 1;
            }
            layoutMs += ms(t);
            // The same frames through the incremental evaluator the HUD uses in game.
            ui::EvaluationCache cache;
            ui::EvaluateTree(*tree, data, services, cache, hud.guiW, hud.guiH);
            t = Clock::now();
            for (int frame = 0; frame < frames; ++frame) {
                hud.tick = frame;
                hud.xpProgress = static_cast<float>(frame % 20) / 20.f;
                if (!ui::EvaluateTree(*tree, data, services, cache, hud.guiW, hud.guiH))
                    return 1;
            }
            cachedMs += ms(t);
        }
        std::printf("[uibench] %zu files, %zu controls: scan %.1f ms, build %.1f ms\n", files, nodes,
                    scanMs / rounds, buildMs / rounds);
        std::printf("RESULT ui_scan=%.2f ui_build=%.2f ui_layout_ms=%.3f ui_layout_incremental_ms=%.3f\n",
                    scanMs / rounds, buildMs / rounds, layoutMs / (rounds * frames), cachedMs / (rounds * frames));
        return 0;
    }
}
