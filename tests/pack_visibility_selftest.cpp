#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/gpu/PackVisibilityPolicy.hpp"
#include "client/systems/gfx/FrustumPlanes.hpp"
#include <cassert>
#include <cstdio>
#include <initializer_list>

int main() {
    using namespace perlin;
    using namespace perlin::gpu;
    struct Frustum { float planes[6][4]{}; };
    Frustum f{};
    f.planes[0][0] = 1.0f;
    auto padded = PackTerrainFrustum(f, true);
    assert(!FrustumVisible(f.planes, -3, 0, 0, -1, 1, 1));
    assert(FrustumVisible(padded.planes, -3, 0, 0, -1, 1, 1));
    assert(!FrustumVisible(padded.planes, -4, 0, 0, -3, 1, 1));
    auto disabled = PackTerrainFrustum(f, false);
    assert(FrustumVisible(disabled.planes, -1000, 0, 0, -999, 1, 1));
    for (bool programmable : {false, true})
        for (bool requested : {false, true})
            for (bool valid : {false, true})
                assert(PackViewShadowCull(programmable, requested, valid) == (!programmable && requested && valid));
    PackShadowRunCache cache;
    assert(!cache.Matches(true, false, 2, true));
    cache.Remember(true, false, 2, true);
    assert(cache.Matches(true, false, 2, true));
    assert(!cache.Matches(true, false, 3, true));
    assert(!cache.Matches(true, false, 2, false));
    assert(!cache.Matches(true, true, 2, true));
    assert(!cache.Matches(false, false, 2, true));
    cache.Clear();
    assert(!cache.Matches(true, false, 2, true));
    cache.Remember(true, true, 2, true);
    assert(!cache.Matches(true, false, 2, true));
    std::puts("pack visibility and shadow draw range caching policy passed");
}
