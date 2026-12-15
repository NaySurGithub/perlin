#include "client/ui/HudData.hpp"

#include <cstdlib>
#include <iostream>

int main() {
    using namespace perlin::ui;
    HudState state;
    state.title = "VICTORY!";
    state.subtitle = "You were the last player standing!";
    state.titleAlpha = 0.75f;
    state.actionBar = "Action bar";
    state.actionBarAlpha = 0.5f;
    state.itemName = "Chest";
    state.itemNameAlpha = 1.0f;
    HudData data(state);
    const auto check = [](bool ok) {
        if (!ok) {
            std::cerr << "HUD text backdrop regression\n";
            std::exit(1);
        }
    };
    perlin::json::Value value;
    check(data.Global("#hud_text_background_alpha", value) && value.IsNumber() && value.NumberOr() == 0);
    check(data.Global("#objective_background_opacity", value) && value.IsNumber() && value.NumberOr() == 0.3);
    check(data.Global("#scoreboard_objective_background_opacity", value) && value.IsNumber() &&
          value.NumberOr() == 0.4);
    check(data.Global("#title_alpha", value) && value.NumberOr() == state.titleAlpha);
    check(data.Global("#hud_title_text_string", value) && value.StringOrEmpty() == state.title);
    check(data.Global("#hud_subtitle_text_string", value) && value.StringOrEmpty() == state.subtitle);
    check(data.Global("#actionbar_alpha", value) && value.NumberOr() == state.actionBarAlpha);
    const auto titles = data.Factory("hud_title_text_factory");
    check(titles.size() == 1);
    check(titles.front().vars.at("$title_alpha").NumberOr() == 0);
    check(!titles.front().vars.at("$show_text_background").BoolOr());
    check(titles.front().vars.at("$title_shadow").BoolOr());
    const auto action = data.Factory("hud_actionbar_text_factory");
    check(action.size() == 1 && action.front().vars.at("$actionbar_text_background_alpha").NumberOr() == 0);
    const auto item = data.Factory("item_text_factory");
    check(item.size() == 1 && !item.front().vars.at("$show_text_background").BoolOr());
    std::cout << "HUD text background and text opacity checks passed\n";
}
