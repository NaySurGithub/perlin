#pragma once
#include "client/systems/model/HudState.hpp"
#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    ui::HudItem ToHudItem(const GameSession::ItemStackInfo& info);
}
