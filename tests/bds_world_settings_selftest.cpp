#include "client/features/singleplayer/BdsLevelSettings.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <iostream>
#include <set>
#include <sstream>

int main() {
    using namespace perlin;
    namespace fs = std::filesystem;
    using bds::SettingsPage;
    for (auto page : {SettingsPage::Rules, SettingsPage::Experiments, SettingsPage::Properties}) {
        std::set<std::string> keys;
        for (const auto& s : bds::Settings(page)) {
            assert(keys.emplace(s.key).second);
            if (s.kind != bds::K::Managed) assert(bds::ValidValue(s, s.initial));
        }
    }
    assert(!bds::ValidValues(SettingsPage::Properties, {{"online-mode", "false"}}));
    assert(!bds::ValidValues(SettingsPage::Properties, {{"server-name", "hello\nallow-list=false"}}));
    assert(!bds::ValidValues(SettingsPage::Rules, {{"randomtickspeed", "-1"}}));
    assert(!bds::ValidValues(SettingsPage::Rules, {{"keepinventory", "yes"}}));
    assert(!bds::ValidValues(SettingsPage::Properties, {{"view-distance", "auto|5"}}));
    assert(!bds::ValidValues(SettingsPage::Properties, {{"player-position-acceptance-threshold", "nan"}}));
    std::ostringstream permissions, allowlist;
    assert(bds::OwnerFiles(permissions, allowlist, "2533274791234567", "World Owner"));
    assert(permissions.str() == "[{\"permission\":\"operator\",\"xuid\":\"2533274791234567\"}]\n");
    assert(allowlist.str().contains("\"name\":\"World Owner\""));
    assert(!bds::OwnerFiles(permissions, allowlist, "123\"", "World Owner"));
    assert(!bds::OwnerFiles(permissions, allowlist, "123", "World\nOwner"));
    assert(bds::JsonString("A\"B\\C") == "\"A\\\"B\\\\C\"");
    screen::WorldLaunch w;
    w.name = "My Creative World";
    w.folder = "My Creative World (1)";
    w.fresh = true;
    w.gameMode = 1;
    w.cheats = true;
    w.bdsProperties = {{"view-distance", "12"}, {"tick-distance", "8"}, {"server-name", "A Test"}};
    w.bdsRules = {{"keepinventory", "true"}, {"randomtickspeed", "3"}};
    w.bdsExperiments = {{"gametest", "true"}, {"villager_trades_rebalance", "false"}};
    std::ostringstream props;
    assert(bds::Properties(props, w, 32, 52000));
    for (auto line : {"view-distance=12\n", "tick-distance=8\n", "server-name=A Test\n", "allow-list=true\n", "default-player-permission-level=member\n", "allow-cheats=true\n"})
        assert(props.str().contains(line));
    assert(!props.str().contains("keepinventory="));
    const auto dir = fs::temp_directory_path() / ("perlin-bds-world-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directories(dir));
    struct Clean { fs::path path; ~Clean() { std::error_code ec; fs::remove_all(path, ec); } } clean{dir};
    assert(bds::WriteWorldProperties(dir, w.bdsProperties));
    assert(bds::ReadWorldProperties(dir) == w.bdsProperties);
    assert(bds::WritePendingSettings(dir, w));
    screen::WorldLaunch recovered;
    assert(bds::ReadPendingSettings(dir, recovered));
    assert(recovered.name == w.name && recovered.bdsRules == w.bdsRules && recovered.bdsExperiments == w.bdsExperiments);
    nbtle::Tag root; root.type = nbtle::Compound;
    root.SetString("LevelName", "original");
    bds::SetNumber(root, "RandomSeed", nbtle::Long, 1234567890123ll);
    bds::SetNumber(root, "keepinventory", nbtle::Byte, 0);
    nbtle::Tag exp; exp.type = nbtle::Compound;
    bds::SetNumber(exp, "unknown_future_flag", nbtle::Byte, 1);
    root.fields.emplace_back("experiments", exp);
    assert(nbtle::WriteLevelDat((dir / "level.dat").string(), root, 10));
    assert(bds::WriteLevelSettings(dir, w));
    nbtle::Tag updated; uint32_t version = 0;
    assert(nbtle::ReadLevelDat((dir / "level.dat").string(), updated, version));
    assert(version == 10 && updated.Str("LevelName") == w.name);
    assert(updated.Int("RandomSeed", 0) == 1234567890123ll);
    assert(updated.Find("keepinventory")->type == nbtle::Byte && updated.Int("keepinventory", 0) == 1);
    assert(updated.Find("randomtickspeed")->type == nbtle::Int && updated.Int("randomtickspeed", 0) == 3);
    const auto* e = updated.Find("experiments");
    assert(e && e->Int("gametest", 0) == 1 && e->Int("unknown_future_flag", 0) == 1);
    assert(e->Int("experiments_ever_used", 0) == 1 && e->Int("saved_with_toggled_experiments", 0) == 1);
    nbtle::Tag backup;
    assert(nbtle::ReadLevelDat((dir / ".perlin-bds-level-before-options.dat").string(), backup, version));
    assert(backup.Str("LevelName") == "original" && backup.Int("keepinventory", -1) == 0);
    assert(bds::WriteLevelSettings(dir, w));
    assert(nbtle::ReadLevelDat((dir / ".perlin-bds-level-before-options.dat").string(), backup, version));
    assert(backup.Str("LevelName") == "original");
    assert(!bds::ApplyLevelSettings(updated, screen::WorldLaunch{.bdsRules = {{"invalid", "true"}}}));
    std::cout << "BDS world settings selftest: ok\n";
}
