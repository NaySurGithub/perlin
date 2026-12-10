#ifdef NDEBUG
#undef NDEBUG
#endif

// Exercise the real include-order failure with the SDK already included.
// On other platforms the matching compile definitions are supplied by the test
// build, so the same header is checked even on Linux CI.
#if defined(_WIN32)
#include <windows.h>
#endif
#include "client/systems/gfx/Frustum.hpp"
#include <cassert>
#include <limits>

int main() {
    using perlin::Frustum;
    const Frustum f = Frustum::FromViewProjection(glm::mat4(1.0f));
    using Result = Frustum::Result;
    assert(f.Test(-.5f, -.5f, .25f, .5f, .5f, .75f) == Result::Inside);
    assert(f.Test(.5f, -.5f, .25f, 1.5f, .5f, .75f) == Result::Intersecting);
    assert(f.Test(2, -.5f, .25f, 3, .5f, .75f) == Result::Outside);
    assert(f.Test(-.5f, -.5f, -2, .5f, .5f, -1) == Result::Outside);
    assert(f.Test(-.5f, -.5f, 1, .5f, .5f, 1) == Result::Inside);
    assert(f.Visible(-.5f, -.5f, .25f, .5f, .5f, .75f));
    assert(!f.Visible(2, -.5f, .25f, 3, .5f, .75f));
    Frustum unordered = f;
    unordered.planes[0][0] = std::numeric_limits<float>::quiet_NaN();
    assert(unordered.Test(-.5f, -.5f, .25f, .5f, .5f, .75f) == Result::Inside);
}
