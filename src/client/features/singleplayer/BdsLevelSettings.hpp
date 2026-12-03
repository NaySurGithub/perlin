#pragma once
#include "client/features/singleplayer/BdsConfiguration.hpp"
#include "util/NbtLE.hpp"

namespace perlin::bds {
    inline void SetNumber(nbtle::Tag& tag, const std::string& key, nbtle::Type type, int64_t value) {
        nbtle::Tag number;
        number.type = type;
        number.integer = value;
        if (auto* existing = tag.Find(key)) *existing = std::move(number);
        else tag.fields.emplace_back(key, std::move(number));
    }
    inline bool ApplyLevelSettings(nbtle::Tag& root, const screen::WorldLaunch& world) {
        if (root.type != nbtle::Compound || !ValidValues(SettingsPage::Rules, world.bdsRules) ||
            !ValidValues(SettingsPage::Experiments, world.bdsExperiments)) return false;
        if (!world.name.empty()) root.SetString("LevelName", world.name);
        for (const auto& [key, value] : world.bdsRules) {
            const auto* s = FindSetting(SettingsPage::Rules, key);
            const bool flag = s->kind == K::Boolean;
            SetNumber(root, key, flag ? nbtle::Byte : nbtle::Int, flag ? (value == "true" ? 1 : 0) : std::stoll(value));
        }
        const bool any = std::ranges::any_of(world.bdsExperiments, [](const auto& p) { return p.second == "true"; });
        if (any) {
            auto* exp = root.Find("experiments");
            if (!exp) {
                nbtle::Tag compound; compound.type = nbtle::Compound;
                root.fields.emplace_back("experiments", std::move(compound));
                exp = root.Find("experiments");
            }
            if (exp->type != nbtle::Compound) return false;
            for (const auto& [key, value] : world.bdsExperiments)
                if (value == "true") SetNumber(*exp, key, nbtle::Byte, 1);
            SetNumber(*exp, "experiments_ever_used", nbtle::Byte, 1);
            SetNumber(*exp, "saved_with_toggled_experiments", nbtle::Byte, 1);
        }
        return true;
    }
    inline constexpr const char* kPendingSettings = ".perlin-bds-pending-options";
    inline bool NeedsLevelSettings(const screen::WorldLaunch& world) {
        return !world.bdsRules.empty() || std::ranges::any_of(world.bdsExperiments, [](const auto& entry) {
            return entry.second == "true";
        }) || (!world.name.empty() && world.name != world.folder);
    }
    inline bool WritePendingSettings(const std::filesystem::path& save, const screen::WorldLaunch& world) {
        if (!ValidValues(SettingsPage::Rules, world.bdsRules) || !ValidValues(SettingsPage::Experiments, world.bdsExperiments) ||
            !SafeSettingText(world.name)) return false;
        std::ofstream out(save / kPendingSettings, std::ios::binary | std::ios::trunc);
        out << "name=" << world.name << '\n';
        for (const auto& [key, value] : world.bdsRules) out << "rule." << key << '=' << value << '\n';
        for (const auto& [key, value] : world.bdsExperiments) out << "experiment." << key << '=' << value << '\n';
        out.close();
        return out.good();
    }
    inline bool ReadPendingSettings(const std::filesystem::path& save, screen::WorldLaunch& world) {
        std::ifstream in(save / kPendingSettings, std::ios::binary);
        if (!in) return false;
        std::string line;
        world.bdsRules.clear(); world.bdsExperiments.clear();
        while (std::getline(in, line)) {
            if (line.size() > 512) return false;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto split = line.find('=');
            if (split == line.npos) return false;
            const auto key = line.substr(0, split), value = line.substr(split + 1);
            if (key == "name") { if (!SafeSettingText(value)) return false; world.name = value; }
            else if (key.starts_with("rule.")) world.bdsRules[key.substr(5)] = value;
            else if (key.starts_with("experiment.")) world.bdsExperiments[key.substr(11)] = value;
            else return false;
        }
        return in.eof() && ValidValues(SettingsPage::Rules, world.bdsRules) && ValidValues(SettingsPage::Experiments, world.bdsExperiments);
    }
    inline bool WriteLevelSettings(const std::filesystem::path& save, const screen::WorldLaunch& world) {
        const auto path = save / "level.dat";
        const auto u8 = path.u8string();
        const std::string utf8(u8.begin(), u8.end());
        uint32_t storage = 0;
        nbtle::Tag tag;
        if (!nbtle::ReadLevelDat(utf8, tag, storage) || !ApplyLevelSettings(tag, world)) return false;
        std::error_code ec;
        // Preserve the exact generated level.dat before editing. Never overwrite a backup.
        const auto backup = save / ".perlin-bds-level-before-options.dat";
        if (!std::filesystem::exists(backup, ec)) {
            if (ec) return false;
            std::filesystem::copy_file(path, backup, std::filesystem::copy_options::none, ec);
            if (ec) return false;
        } else if (ec || std::filesystem::is_symlink(backup, ec) || !std::filesystem::is_regular_file(backup, ec)) return false;
        if (!nbtle::WriteLevelDat(utf8, tag, storage)) return false;
        if (!world.name.empty()) {
            std::ofstream out(save / "levelname.txt", std::ios::binary | std::ios::trunc);
            out << world.name;
            out.close();
            if (!out) return false;
        }
        return true;
    }
}
