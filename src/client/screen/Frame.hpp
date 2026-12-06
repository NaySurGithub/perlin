#pragma once

namespace perlin {
    class GameSession;
    namespace ui {
        class Hud;
    }
}

namespace perlin::screen {

    struct Frame {
        ui::Hud& hud;
        GameSession* live = nullptr;
        int fbW = 0, fbH = 0;
    };

}
