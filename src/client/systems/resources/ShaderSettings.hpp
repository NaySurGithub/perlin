#pragma once
#include "client/systems/resources/ShaderPack.hpp"
#include "util/JsonValue.hpp"
#include <algorithm>
#include <string_view>
#include <utility>

namespace perlin {
    inline constexpr int kShaderSettingSlots = 36;

    // The four effects uniforms follow the original 32 legacy settings.
    // Parse the entire supported layout, rather than losing the last group.
    inline std::vector<ShaderSetting> ParseShaderSettings(std::string_view meta) {
        std::vector<ShaderSetting> out;
        json::Value root;
        std::string error;
        if (!json::Value::Parse(meta, root, error) || !root.IsObject())
            return out;
        const json::Value* list = root.Find("settings");
        if (!list || !list->IsArray())
            return out;
        std::string group;
        int nextSlot = 0;
        for (const json::Value& obj : list->ArrayOrEmpty()) {
            if (out.size() >= kShaderSettingSlots)
                break;
            if (!obj.IsObject())
                continue;
            if (const json::Value* g = obj.Find("group"); g && g->IsString())
                group = g->StringOrEmpty();
            ShaderSetting s;
            const json::Value* id = obj.Find("id");
            s.id = id ? id->StringOr("") : "";
            if (s.id.empty())
                continue;
            const auto str = [&](const char* name) {
                const json::Value* v = obj.Find(name);
                return v ? v->StringOr("") : std::string();
            };
            const auto num = [&](const char* name, double fallback) {
                const json::Value* v = obj.Find(name);
                if (!v)
                    return fallback;
                if (v->IsBool())
                    return v->BoolOr() ? 1.0 : 0.0;
                return v->NumberOr(fallback);
            };
            s.label = str("label");
            if (s.label.empty())
                s.label = s.id;
            s.group = group;
            s.toggle = str("type") == "toggle";
            s.min = s.toggle ? 0.0 : num("min", 0.0);
            s.max = s.toggle ? 1.0 : num("max", 1.0);
            if (s.max < s.min)
                std::swap(s.min, s.max);
            s.step = s.toggle ? 1.0 : std::max(1.0e-4, num("step", 0.1));
            s.def = std::clamp(num("default", s.min), s.min, s.max);
            s.slot = static_cast<int>(num("slot", static_cast<double>(nextSlot)));
            if (s.slot < 0 || s.slot >= kShaderSettingSlots)
                s.slot = -1;
            else
                nextSlot = s.slot + 1;
            if (const json::Value* labels = obj.Find("labels"); labels && labels->IsArray())
                for (const json::Value& l : labels->ArrayOrEmpty())
                    s.labels.push_back(l.StringOr(""));
            out.push_back(std::move(s));
        }
        return out;
    }
}
