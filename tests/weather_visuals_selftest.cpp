#include "client/systems/renderer/WeatherVisuals.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
using namespace perlin::weather_visuals;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); std::abort(); } } while (false)
static bool Near(float a, float b) { return std::abs(a - b) < 0.00001f; }
int main() {
    CHECK(Near(Opacity(false, 0, 10, 1), 1));
    CHECK(Near(Opacity(true, 0, 10, 1), 0.8f));
    CHECK(Near(Opacity(false, 100, 10, 1), 0.5f));
    CHECK(Near(Opacity(false, 200, 10, 1), 0));
    CHECK(Near(Opacity(true, 200, 10, 1), 0.2f));
    CHECK(Near(Opacity(false, 100, 10, 0.5f), 0.25f));
    CHECK(Near(RainFog(1, 15, true), 1));
    CHECK(Near(RainFog(1, 0, true), 0));
    CHECK(Near(RainFog(0.5f, 6, true), 0.2f));
    CHECK(Near(RainFog(1, 15, false), 0));
    CHECK(Near(RainScroll(32, 0.5f, 0, 0, 0), -0.046875f));
    CHECK(Near(RainScroll(64, 0.5f, 0, 0, 0), RainScroll(32, 0.5f, 0, 0, 0)));
    CHECK(ColumnSeed(0, 0) == 0);
    CHECK(ColumnSeed(-30000000, 30000000) == 0xf1fcd200u);
    std::puts("weather visuals selftest passed");
}
