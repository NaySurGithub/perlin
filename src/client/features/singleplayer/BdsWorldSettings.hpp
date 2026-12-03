#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <locale>
#include <sstream>
#include <span>
#include <string>
#include <string_view>

namespace perlin::bds {
    using Values = std::map<std::string, std::string>;
    enum class SettingKind { Boolean, Integer, Decimal, Choice, Text, Managed };
    struct Setting {
        const char* key;
        const char* label;
        const char* initial;
        SettingKind kind;
        double min = 0, max = 0;
        const char* choices = "";
    };
    using K = SettingKind;
    // Bedrock 26.60/26.66 stock settings. Network/identity controls are deliberately
    // not editable for a managed singleplayer server. Defaults shown here match
    // the generated properties, not a public dedicated server's defaults.
    inline constexpr Setting kProperties[] = {
        {"server-name", "Server Name", "Perlin Singleplayer", K::Text},
        {"gamemode", "Game Mode (Game tab)", "World selection", K::Managed},
        {"difficulty", "Difficulty (Game tab)", "World selection", K::Managed},
        {"allow-cheats", "Cheats (Game tab)", "World selection", K::Managed},
        {"level-name", "World Folder", "World selection", K::Managed},
        {"level-seed", "Seed (World tab)", "World selection", K::Managed},
        {"force-gamemode", "Force Default Game Mode", "false", K::Boolean},
        {"view-distance", "View Distance (chunks)", "auto", K::Choice, 0, 0, "auto|5|8|10|12|16|20|24|32|48|64|96"},
        {"tick-distance", "Simulation Distance", "4", K::Integer, 4, 12},
        {"player-idle-timeout", "Idle Timeout (minutes)", "0", K::Integer, 0, 2147483647},
        {"max-threads", "Maximum Threads (0 = auto)", "0", K::Integer, 0, 2147483647},
        {"texturepack-required", "Require Resource Packs", "false", K::Boolean},
        {"content-log-file-enabled", "Separate Content Log File", "false", K::Boolean},
        {"content-log-console-output-enabled", "Log Content to Perlin", "true", K::Boolean},
        {"content-log-level", "Content Log Level", "info", K::Choice, 0, 0, "verbose|info|warning|error"},
        {"compression-threshold", "Compression Threshold", "1", K::Integer, 0, 65535},
        {"compression-algorithm", "Compression Algorithm", "zlib", K::Choice, 0, 0, "zlib|snappy"},
        {"server-authoritative-movement-strict", "Strict Movement", "false", K::Boolean},
        {"server-authoritative-dismount-strict", "Strict Dismount", "false", K::Boolean},
        {"server-authoritative-entity-interactions-strict", "Strict Entity Interaction", "false", K::Boolean},
        {"player-position-acceptance-threshold", "Position Tolerance", "0.5", K::Decimal, 0.000001, 1000},
        {"player-movement-action-direction-threshold", "Action Direction Threshold", "0.85", K::Decimal, 0, 1},
        {"server-authoritative-block-breaking", "Server Block Breaking", "false", K::Boolean},
        {"server-authoritative-block-breaking-range-scalar", "Block Breaking Range Scalar", "1.5", K::Decimal, 1.000001, 1000},
        {"chat-restriction", "Chat Restriction", "None", K::Choice, 0, 0, "None|Dropped|Disabled"},
        {"disable-player-interaction", "Disable Player Interaction", "false", K::Boolean},
        {"client-side-chunk-generation-enabled", "Client-side Chunk Generation", "true", K::Boolean},
        {"block-network-ids-are-hashes", "Hashed Block IDs", "true", K::Boolean},
        {"disable-custom-skins", "Disable Custom Skins", "false", K::Boolean},
        {"server-build-radius-ratio", "Server Build Radius Ratio", "Disabled", K::Choice, 0, 0, "Disabled|0.0|0.1|0.2|0.3|0.4|0.5|0.6|0.7|0.8|0.9|1.0"},
        {"disable-client-vibrant-visuals", "Disable Vibrant Visuals", "true", K::Boolean},
        {"allow-outbound-script-debugging", "Outbound Script Debugging", "false", K::Boolean},
        {"allow-inbound-script-debugging", "Inbound Script Debugging", "Managed: off", K::Managed},
        {"force-inbound-debug-port", "Inbound Debug Port", "Managed: off", K::Managed},
        {"script-debugger-auto-attach", "Debugger Auto Attach", "disabled", K::Choice, 0, 0, "disabled|connect"},
        {"script-debugger-auto-attach-connect-address", "Debugger Connect Address", "localhost:19144", K::Text},
        {"script-debugger-auto-attach-timeout", "Debugger Timeout (seconds)", "0", K::Integer, 0, 2147483647},
        {"script-debugger-passcode", "Debugger Passcode", "", K::Text},
        {"script-watchdog-enable", "Script Watchdog", "true", K::Boolean},
        {"script-watchdog-enable-exception-handling", "Watchdog Exception Handling", "true", K::Boolean},
        {"script-watchdog-enable-shutdown", "Watchdog Shutdown", "true", K::Boolean},
        {"script-watchdog-hang-exception", "Watchdog Hang Exception", "true", K::Boolean},
        {"script-watchdog-hang-threshold", "Watchdog Hang (ms)", "10000", K::Integer, 1, 2147483647},
        {"script-watchdog-spike-threshold", "Watchdog Spike (ms)", "100", K::Integer, 0, 2147483647},
        {"script-watchdog-slow-threshold", "Watchdog Slow (ms)", "10", K::Integer, 0, 2147483647},
        {"script-watchdog-memory-warning", "Watchdog Memory Warning (MB)", "100", K::Integer, 0, 2000},
        {"script-watchdog-memory-limit", "Watchdog Memory Limit (MB)", "250", K::Integer, 0, 2000},
        {"diagnostics-capture-auto-start", "Diagnostics Capture", "false", K::Boolean},
        {"diagnostics-capture-max-files", "Diagnostics Max Files", "5", K::Integer, 0, 2147483647},
        {"diagnostics-capture-max-file-size", "Diagnostics File Size (bytes)", "2097152", K::Integer, 1, 2147483647},
        {"transport", "Transport", "NetherNet", K::Managed},
        {"server-ip", "Server Address", "127.0.0.1", K::Managed},
        {"server-port", "Server Port", "Automatic", K::Managed},
        {"server-portv6", "IPv6 Port", "Automatic", K::Managed},
        {"enable-lan-visibility", "LAN Visibility", "Off", K::Managed},
        {"max-players", "Maximum Players", "1", K::Managed},
        {"online-mode", "Online Authentication", "On", K::Managed},
        {"allow-list", "Allow List", "Owner only", K::Managed},
        {"default-player-permission-level", "Permissions", "Owner: operator", K::Managed},
    };
    // These are Bedrock level.dat gamerule keys, not server.properties keys.
    inline constexpr Setting kRules[] = {
        {"pvp", "Friendly Fire", "true", K::Boolean},
        {"showcoordinates", "Show Coordinates", "false", K::Boolean},
        {"showdaysplayed", "Show Days Played", "false", K::Boolean},
        {"locatorbar", "Player Waypoints", "true", K::Boolean},
        {"dofiretick", "Fire Spreads", "true", K::Boolean},
        {"recipesunlock", "Recipes Unlock", "true", K::Boolean},
        {"dolimitedcrafting", "Limited Crafting", "false", K::Boolean},
        {"tntexplodes", "TNT Explodes", "true", K::Boolean},
        {"respawnblocksexplode", "Respawn Blocks Explode", "true", K::Boolean},
        {"domobloot", "Mob Loot", "true", K::Boolean},
        {"naturalregeneration", "Natural Regeneration", "true", K::Boolean},
        {"dotiledrops", "Block Drops", "true", K::Boolean},
        {"doimmediaterespawn", "Immediate Respawn", "false", K::Boolean},
        {"playerssleepingpercentage", "Sleeping Percentage", "100", K::Integer, 0, 100},
        {"spawnradius", "Spawn Radius", "5", K::Integer, 0, 128},
        {"dodaylightcycle", "Day/Night Cycle", "true", K::Boolean},
        {"keepinventory", "Keep Inventory", "false", K::Boolean},
        {"domobspawning", "Mob Spawning", "true", K::Boolean},
        {"mobgriefing", "Mob Griefing", "true", K::Boolean},
        {"doentitydrops", "Entity Drops", "true", K::Boolean},
        {"doweathercycle", "Weather Cycle", "true", K::Boolean},
        {"commandblocksenabled", "Command Blocks", "true", K::Boolean},
        {"commandblockoutput", "Command Block Output", "true", K::Boolean},
        {"sendcommandfeedback", "Command Feedback", "true", K::Boolean},
        {"drowningdamage", "Drowning Damage", "true", K::Boolean},
        {"falldamage", "Fall Damage", "true", K::Boolean},
        {"firedamage", "Fire Damage", "true", K::Boolean},
        {"freezedamage", "Freeze Damage", "true", K::Boolean},
        {"doinsomnia", "Phantom Spawning", "true", K::Boolean},
        {"showdeathmessages", "Death Messages", "true", K::Boolean},
        {"showtags", "Show Name Tags", "true", K::Boolean},
        {"projectilescanbreakblocks", "Projectiles Break Blocks", "true", K::Boolean},
        {"randomtickspeed", "Random Tick Speed", "1", K::Integer, 0, 4096},
        {"maxcommandchainlength", "Max Command Chain Length", "65536", K::Integer, 0, 2147483647},
        {"functioncommandlimit", "Function Command Limit", "10000", K::Integer, 0, 2147483647},
    };
    // Known Bedrock NBT IDs. The exact exposed set is version-specific.
    inline constexpr Setting kExperiments[] = {
        {"villager_trades_rebalance", "Villager Trade Rebalancing", "false", K::Boolean},
        {"upcoming_creator_features", "Upcoming Creator Features", "false", K::Boolean},
        {"gametest", "Beta APIs", "false", K::Boolean},
        {"experimental_creator_cameras", "Experimental Creator Cameras", "false", K::Boolean},
        {"furnace_recipe_book", "Furnace Recipe Book", "false", K::Boolean},
        {"voxel_shapes", "Voxel Shapes", "false", K::Boolean},
    };
    inline constexpr int kPageRows = 3; // default before the viewport is known
    inline constexpr int RowsForHeight(int h) { return std::max(1, (h - 88) / 23); }
    enum class SettingsPage : uint8_t { Rules, Experiments, Properties };
    inline std::span<const Setting> Settings(SettingsPage page) {
        switch (page) {
        case SettingsPage::Rules: return kRules;
        case SettingsPage::Experiments: return kExperiments;
        default: return kProperties;
        }
    }
    inline const Setting* FindSetting(SettingsPage page, std::string_view key) {
        for (const auto& setting : Settings(page)) if (setting.key == key) return &setting;
        return nullptr;
    }
    inline bool SafeSettingText(std::string_view value) {
        return value.size() <= 256 && std::ranges::none_of(value, [](unsigned char c) { return c < 32 || c == 127; });
    }
    inline bool ValidValue(const Setting& s, std::string_view v) {
        if (!SafeSettingText(v)) return false;
        switch (s.kind) {
        case K::Managed: return false;
        case K::Boolean: return v == "true" || v == "false";
        case K::Text: return v.find(';') == std::string_view::npos;
        case K::Choice: {
            std::string_view choices(s.choices);
            while (!choices.empty()) {
                auto split = choices.find('|');
                if (choices.substr(0, split) == v) return true;
                if (split == choices.npos) break;
                choices.remove_prefix(split + 1);
            }
            return false;
        }
        case K::Integer: {
            int64_t n = 0;
            auto [p, e] = std::from_chars(v.data(), v.data() + v.size(), n);
            return e == std::errc{} && p == v.data() + v.size() && n >= s.min && n <= s.max;
        }
        case K::Decimal: {
            double n = 0;
            std::istringstream in{std::string(v)};
            in.imbue(std::locale::classic());
            in >> std::noskipws >> n;
            return in && in.eof() && std::isfinite(n) && n >= s.min && n <= s.max;
        }
        }
        return false;
    }
    inline std::string Value(const Values& values, const Setting& setting) {
        const auto it = values.find(setting.key);
        return it != values.end() && ValidValue(setting, it->second) ? it->second : setting.initial;
    }
    inline bool ValidValues(SettingsPage page, const Values& values) {
        for (const auto& [key, value] : values) {
            const auto* s = FindSetting(page, key);
            if (!s || !ValidValue(*s, value)) return false;
        }
        return true;
    }
}
