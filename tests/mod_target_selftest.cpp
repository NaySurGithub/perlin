#include "client/systems/mods/ModTargets.hpp"
#include <cstdio>
using namespace perlin;
int main() {
    const struct Case {
        const char* manifest;
        bool client, server;
    } cases[] = {{"{}", true, false},
                 {R"({"target":"client"})", true, false},
                 {R"({"target":"server"})", false, true},
                 {R"({"target":["client","server"]})", true, true},
                 {R"({"target":[]})", false, false},
                 {R"({"target":true})", false, false},
                 {R"({"target":"unknown"})", false, false},
                 {R"({"target":[null,"server"]})", false, true},
                 {R"({"target":"SERVER"})", false, false}};
    for (const auto& c : cases) {
        json::Value v;
        std::string e;
        if (!json::Value::Parse(c.manifest, v, e))
            return 1;
        const auto t = mods::ParseModTargets(v);
        if (t.client != c.client || t.server != c.server)
            return 2;
    }
    std::puts("9 mod-target classification cases passed");
}
