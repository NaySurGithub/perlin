#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/gpu/PackTargetPolicy.hpp"
#include <cassert>
using conduit::format_use;
using perlin::gpu::ChoosePackTarget;
int main() {
    constexpr auto render = format_use::sampled | format_use::color_target | format_use::blendable;
    constexpr auto linear = render | format_use::sampled_linear;
    auto a = ChoosePackTarget(linear, linear, true, true);
    assert(a.valid && !a.fallback && a.linear);
    a = ChoosePackTarget(format_use::none, linear, true, true);
    assert(a.valid && a.fallback && a.linear);
    a = ChoosePackTarget(render, linear, true, true);
    assert(a.valid && a.fallback && a.linear);
    a = ChoosePackTarget(render, linear, false, true);
    assert(a.valid && !a.fallback && !a.linear);
    a = ChoosePackTarget(render, render, true, true);
    assert(a.valid && !a.fallback && !a.linear);
    a = ChoosePackTarget(format_use::none, render, true, true);
    assert(a.valid && a.fallback && !a.linear);
    assert(!ChoosePackTarget(format_use::none, format_use::none, true, true).valid);
    a = ChoosePackTarget(render, linear, true, false);
    assert(a.valid && !a.fallback && a.linear);
}
