#include "client/systems/player/PlayerFov.hpp"
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include "player_fov_reference.hpp"

static void Check(bool ok, const char* reason) {
    if (!ok) {
        std::cerr << reason << '\n';
        std::exit(1);
    }
}
static bool Near(float a, float b) {
    return std::abs(a - b) < 0.00001f;
}
static float Float(uint32_t bits) {
    return std::bit_cast<float>(bits);
}
int main() {
    using namespace perlin;
    // Retain legacy native Bedrock target vectors as an independent reference;
    // they are no longer used by the Java-style production camera.
    for (const auto& r : targetReferences)
        Check(std::bit_cast<uint32_t>(
                  MovementFovTarget(Float(r.speed), Float(r.walk), r.flying, r.slowness)) == r.target,
              "legacy Bedrock target changed");
    Check(Near(JavaMovementFovTarget(.1f, .1f, false), 1.0f), "walking neutral");
    Check(Near(JavaMovementFovTarget(.13f, .1f, false), 1.15f), "sprinting");
    Check(Near(JavaMovementFovTarget(.12f, .1f, false), 1.1f), "speed I");
    Check(Near(JavaMovementFovTarget(.156f, .1f, false), 1.28f), "speed I + sprint");
    Check(Near(JavaMovementFovTarget(.085f, .1f, false), .925f), "slowness I");
    Check(Near(JavaMovementFovTarget(.1f, .1f, true), 1.1f), "flying");
    Check(Near(JavaMovementFovTarget(.13f, .1f, true), 1.265f), "flying + sprint");
    Check(Near(JavaMovementFovTarget(.1f, .1f, false, 0), 1.0f), "bow start");
    Check(Near(JavaMovementFovTarget(.1f, .1f, false, 10), .9625f), "bow half");
    Check(Near(JavaMovementFovTarget(.1f, .1f, false, 20), .85f), "bow fully drawn");
    Check(Near(JavaMovementFovTarget(.1f, .1f, false, 999), .85f), "bow capped");
    Check(Near(JavaMovementFovTarget(.13f, .1f, false, -1, true, 0), .1f),
          "spyglass bypasses effects toggle");
    Check(Near(JavaMovementFovTarget(.13f, .1f, false, -1, false, 0), 1.0f), "effects disabled");
    Check(Near(JavaMovementFovTarget(.13f, .1f, false, -1, false, .5f), 1.075f), "Java effect interpolation");
    Check(Near(JavaFluidFovFactor(true, true), 6.f / 7.f), "fluid FOV");
    Check(JavaFluidFovFactor(true, false) == 1 && JavaFluidFovFactor(false, true) == 1, "fluid off");
    PlayerFov fov;
    Check(fov.Sample(0.5f) == 1, "initial FOV");
    fov.Tick(1.15f);
    Check(Near(fov.Sample(0), 1) && Near(fov.Sample(.5f), 1.0375f) && Near(fov.Sample(1), 1.075f),
          "first sprint tick");
    fov.Tick(1.15f);
    Check(Near(fov.Sample(1), 1.1125f), "second sprint tick");
    fov.Tick(1);
    Check(Near(fov.Sample(1), 1.05625f), "release");
    fov.Tick(100);
    Check(fov.Sample(1) == 1.5f, "upper camera clamp");
    fov.Tick(-100);
    Check(Near(fov.Sample(1), .1f), "lower camera clamp");
    fov.Reset();
    Check(fov.Sample(0) == 1 && fov.Sample(1) == 1, "session reset");
    PlayerFov low, high;
    for (float target : {1.f, 1.15f, 1.28f, .85f, .1f, 1.f}) {
        low.Tick(target);
        high.Tick(target);
        for (int i = 0; i < 12; ++i)
            (void)high.Sample(i / 12.f);
        Check(low.Sample(.5f) == high.Sample(.5f), "sampling at high FPS changes tick state");
    }
    for (float bad :
         {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        Check(std::isfinite(JavaMovementFovTarget(.1f, bad, false)), "bad walking attribute poisons FOV");
    Check(fov.Sample(-1) == fov.Sample(0) && fov.Sample(2) == fov.Sample(1), "partial tick bounds");
    std::cout
        << "Java 26.3 FOV targets, 20Hz smoothing, clamp, effect toggle, bow, scope and fluid tests passed\n";
}
