#pragma once
#include "util/JsonValue.hpp"
namespace perlin::mods {
    struct ModTargets {
        bool client = true, server = false;
    };
    inline ModTargets ParseModTargets(const json::Value& manifest) {
        const auto* target = manifest.Find("target");
        if (!target)
            return {};
        ModTargets out{false, false};
        const auto add = [&](const json::Value& v) {
            if (!v.IsString())
                return;
            out.client |= v.StringOrEmpty() == "client";
            out.server |= v.StringOrEmpty() == "server";
        };
        if (target->IsArray())
            for (const auto& v : target->ArrayOrEmpty())
                add(v);
        else
            add(*target);
        return out;
    }
}
