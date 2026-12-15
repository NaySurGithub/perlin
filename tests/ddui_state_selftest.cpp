#include "client/systems/multiplayer/DduiState.hpp"
#include <iostream>
#include <limits>
using namespace perlin;
using namespace perlin::ui;
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            std::cerr << "failed at line " << __LINE__ << ": " #expr "\n";                                   \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int main() {
    DduiScreen screen{"minecraft:custom_form", 7, 42};
    CHECK(screen.StoreName() == "custom_form_data_42");
    DduiState state;
    json::Value form;
    std::string error;
    CHECK(json::Value::Parse(
        R"({"layout":{"0":{"toggled":false,"value":3}},"title":"Test","layout[1]":{"text":"a"}})", form,
        error));
    const auto name = screen.StoreName();
    CHECK(state.Change(name, "modalForm", 4, form));
    CHECK(state.Change(name, "other", 0, json::Value(true)));
    CHECK(!state.Change(name, "modalForm", 3, form));
    CHECK(state.Update(name, "modalForm", "layout[0].toggled", {4, 1}, json::Value(true)));
    CHECK(!state.Update(name, "modalForm", "layout[0].toggled", {4, 1}, json::Value(false)));
    CHECK(!state.Update(name, "modalForm", "layout[0].toggled", {3, 99}, json::Value(false)));
    CHECK(!state.Update(name, "modalForm", "layout[0].toggled", {4, 2}, json::Value("bad")));
    CHECK(!state.Update(name, "modalForm", "layout[0].unknown", {4, 1}, json::Value(true)));
    CHECK(state.Update(name, "modalForm", "layout[1].text", {4, 1}, json::Value("b")));
    CHECK(DduiState::At(*state.Read(name, "modalForm"), "layout[1].text")->StringOrEmpty() == "b");
    CHECK(DduiState::At(*state.Read(name, "modalForm"), "layout[0].toggled")->BoolOr());
    auto next = state.Next(name, "modalForm", "layout[0].toggled");
    CHECK(next && next->property == 4 && next->path == 2);
    CHECK(state.Change(name, "modalForm", 5, form));
    next = state.Next(name, "modalForm", "layout[0].toggled");
    CHECK(next && next->property == 5 && next->path == 1);
    CHECK(state.Remove(name, ""));
    CHECK(!state.Read(name, "modalForm") && !state.Read(name, "other"));
    json::Value options;
    CHECK(json::Value::Parse(R"([{"label":"One","value":42},{"label":{"text":"Two"},"value":-7}])", options,
                             error));
    auto parsed = ReadDduiOptions(options);
    CHECK(parsed.size() == 2 && parsed[0].label.StringOrEmpty() == "One" && parsed[0].value == 42);
    CHECK(parsed[1].label.Find("text")->StringOrEmpty() == "Two" && parsed[1].value == -7);
    CHECK(DduiOptionIndex({42, -7}, -7) == 1 && DduiOptionIndex({42, -7}, 0) == -1);
    json::Value literals;
    CHECK(json::Value::Parse(R"({"a":{"b":{"c":1}},"a.b":{"c":2},"a.b.c":{"d":3}})", literals, error));
    CHECK(DduiState::At(literals, "a.b.c.d")->NumberOr() == 3);
    const auto toggle = DduiState::VariableName(name, "layout[0].toggled");
    const auto number = DduiState::VariableName(name, "layout[0].value");
    const auto text = DduiState::VariableName(name, "title");
    CHECK(state.SetVariable(toggle, 4, json::Value(false)));
    CHECK(state.SetVariable(number, 9, json::Value(3)));
    CHECK(state.SetVariable(text, 12, json::Value("Hello")));
    CHECK(state.NextVariable(name, "layout[0].toggled", json::Value(true)) == 5u);
    CHECK(state.NextVariable(name, "layout.0.toggled", json::Value(true)) == 5u);
    CHECK(state.NextVariable(name, "layout[0].value", json::Value(4.5)) == 10u);
    CHECK(state.NextVariable(name, "title", json::Value("World")) == 13u);
    CHECK(!state.NextVariable(name, "layout[0].toggled", json::Value(1)));
    CHECK(!state.NextVariable(name, "layout[0].value", json::Value("4")));
    CHECK(!state.NextVariable(name, "layout[0].value", json::Value(std::numeric_limits<double>::infinity())));
    CHECK(!state.NextVariable(name, "title", json::Value::MakeObject()));
    CHECK(!state.NextVariable(name, "missing", json::Value(true)));
    CHECK(!state.NextVariable("missing", "title", json::Value("World")));
    CHECK(state.SetVariable(toggle, 5, json::Value(true)));
    CHECK(state.NextVariable(name, "layout[0].toggled", json::Value(false)) == 6u);
    std::cout << "DDUI data-store lifecycle, scalar types and counters passed\n";
    return 0;
}
