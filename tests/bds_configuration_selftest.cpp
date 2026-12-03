#include "client/features/singleplayer/BdsConfiguration.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <sstream>

int main() {
    using namespace perlin;
    screen::WorldLaunch w;
    assert(w.software == ui::WorldSoftware::Bds);
    w.folder = "New World (1)";
    w.seedText = "-123456";
    w.fresh = true;
    w.gameMode = 1;
    w.difficulty = 3;
    w.cheats = true;
    std::ostringstream out;
    assert(bds::Properties(out, w, 32, 52000));
    const auto p = out.str();
    for (const char* expected : {"transport=nethernet\n", "server-ip=127.0.0.1\n", "online-mode=true\n",
                                 "enable-lan-visibility=false\n", "max-players=1\n", "server-port=52000\n",
                                 "server-portv6=52001\n", "level-name=New World (1)\n", "level-seed=-123456\n",
                                 "gamemode=creative\n", "difficulty=hard\n", "allow-cheats=true\n", "view-distance=32\n"})
        assert(p.contains(expected));
    w.fresh = false;
    std::ostringstream reopen;
    assert(bds::Properties(reopen, w, 2, 52000));
    assert(!reopen.str().contains("level-seed="));
    assert(reopen.str().contains("view-distance=5\n"));
    for (auto bad : {"", "..", "../other", "a/b", "a\\b", "C:drive", "x\nonline-mode=false"}) {
        w.folder = bad;
        std::ostringstream rejected;
        assert(!bds::Properties(rejected, w, 32, 52000));
        assert(rejected.str().empty());
    }
    w.folder = "valid";
    w.seedText = "a\nserver-ip=0.0.0.0";
    std::ostringstream rejected;
    assert(!bds::Properties(rejected, w, 32, 52000));
    w.seedText = "42";
    assert(!bds::Properties(rejected, w, 32, 65535));
    std::cout << "BDS configuration selftest: ok\n";
}
