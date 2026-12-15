#include "client/selftest/Check.hpp"
#include "client/systems/multiplayer/ItemCooldowns.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaForgeStatus.hpp"
#include "network/java/JavaTextures.hpp"

int main() {
    using namespace perlin;
    selftest::Checker test("jsonui_value_integration_selftest");
    json::Value value;
    std::string error;
    const auto parse = [&](std::string_view text) {
        const bool ok = json::Value::Parse(text, value, error);
        test.Check(ok, "JSON parses with shared variant Value");
        return ok;
    };
    if (parse(R"({"text":"page","color":"red","bold":true,"clickEvent":{"action":"change_page","value":2}})")) {
        const auto style = java::Style(value, {});
        test.Check(style.color == 'c' && style.bold, "chat style reads strings and bools");
        test.Equal(java::ClickAction(value, {}), std::string("java:page:2"), "integer page action");
    }
    const auto chat = java::ReadRichChat(R"([{"text":"one"},{"text":"two","clickEvent":{"action":"open_url","value":"https://example.org"}}])");
    test.Check(chat.text.find("one") != std::string::npos && chat.text.find("two") != std::string::npos &&
                   chat.actions.size() == 1 && chat.actions[0].command == "url:https://example.org",
               "chat arrays preserve clickable text");
    if (parse(R"({"modinfo":{"type":"FML","modList":[{"modid":"test","version":"1"},{"modid":3}]}})")) {
        const auto forge = java::v1122::ReadForgeStatus(value);
        test.Check(forge && forge->mods.size() == 1 && forge->mods[0].first == "test", "Forge status array");
    }
    if (parse(R"({"profile":{"properties":[{"name":"textures","value":"eyJ0ZXh0dXJlcyI6eyJTS0lOIjp7InVybCI6Imh0dHBzOi8vdGV4dHVyZXMubWluZWNyYWZ0Lm5ldC90ZXh0dXJlL2FiY2RlZjAxMjM0NTY3ODlhYmNkZWYwMTIzNDU2Nzg5YWJjZGVmMDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODkifX19"}]}})")) {
        test.Check(!java::HeadProfileTexture(value).empty(), "profile texture resolves through array accessors");
    }
    if (parse(R"({"category":"shield","type":"attack","duration":2})")) {
        const auto def = itemcooldown::ComponentDefinition(&value);
        test.Check(def && def->type == itemcooldown::Type::Attack && def->durationTicks == 40,
                   "cooldown string and integer fields");
    }
    // Network NBT: compound with three named byte tags and an end marker.
    const std::vector<uint8_t> nbt{10, 0, 1, 1, 'a', 0, 1, 1, 'b', 1, 1, 1, 'c', 7, 0};
    const bool decoded = NetworkNbtToJson(nbt, value);
    const auto* a = value.Find("a");
    const auto* b = value.Find("b");
    const auto* c = value.Find("c");
    test.Check(decoded && a && a->IsBool() && !a->BoolOr() && b && b->BoolOr() &&
                   c && c->IsNumber() && c->NumberOr() == 7,
               "NBT boolean and non-boolean bytes have valid variant representations");
    return test.Finish();
}
