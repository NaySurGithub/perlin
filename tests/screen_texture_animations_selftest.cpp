#include "client/systems/multiplayer/ScreenTextureAnimations.hpp"

#include <cstdio>

int main() {
    using perlin::ScreenTextureAnimations;
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            std::fprintf(stderr, "FAIL screen texture animation: %s\n", message);
        return condition;
    };

    ScreenTextureAnimations animations;
    animations.Tick();
    bool passed = check(!animations.Current(), "an idle tick does not start an effect");

    animations.Enqueue(31);
    const auto first = animations.Current();
    passed &= check(first && first->effect == 31 && first->progress == 0.0f,
                    "the first effect starts immediately");
    for (int i = 0; i < 20; ++i)
        animations.Tick();
    animations.Enqueue(0xffffffff);
    const auto middle = animations.Current();
    passed &= check(middle && middle->effect == 31 && middle->progress == 0.5f,
                    "enqueueing another effect does not restart the current timer");
    for (int i = 0; i < 19; ++i)
        animations.Tick();
    const auto last = animations.Current();
    passed &= check(last && last->effect == 31 && last->progress > 0.95f,
                    "the first effect remains active through tick 39");
    animations.Tick();
    const auto second = animations.Current();
    passed &= check(second && second->effect == 0xffffffff && second->progress == 0.0f,
                    "tick 40 starts the queued unsigned effect ID");
    for (int i = 0; i < 40; ++i)
        animations.Tick();
    passed &= check(!animations.Current(), "the second effect also uses 40 ticks");
    return passed ? 0 : 1;
}
