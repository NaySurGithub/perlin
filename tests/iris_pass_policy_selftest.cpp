#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/javashaders/PassPolicy.hpp"
#include "client/systems/renderer/gpu/PackAttachmentRouting.hpp"
#include "client/systems/renderer/gpu/PackFrameWork.hpp"
#include <cassert>
#include <iostream>
#include <map>
#include <vector>

int main() {
    using namespace perlin::jshader;
    using namespace perlin::gpu;
    static_assert(EffectiveParticleOrder(ParticleOrder::Automatic, true) == ParticleOrder::After);
    static_assert(EffectiveParticleOrder(ParticleOrder::Automatic, false) == ParticleOrder::Mixed);
    static_assert(ParticleBefore(ParseParticleOrder("before"), true));
    static_assert(ParticleBefore(ParseParticleOrder("mixed"), false));
    static_assert(!ParticleBefore(ParseParticleOrder("mixed"), true));
    static_assert(!ParticleBefore(ParseParticleOrder("after"), false));
    static_assert(PassBufferIndex("shadowcomp12", "shadowcolor1", -1) == 1);
    static_assert(PassBufferIndex("shadow_solid", "shadowcolor", -1) == 0);
    static_assert(PassBufferIndex("shadowcomp", "colortex0", 0) == -1);
    static_assert(PassBufferIndex("composite", "colortex3", 3) == 3);
    static_assert(DrawPartitionIndependent("void main(){ gl_Position = ftransform(); }"));
    static_assert(!DrawPartitionIndependent("gl_PrimitiveID"));
    static_assert(!DrawPartitionIndependent("imageStore(x,p,c)"));
    static_assert(!DrawPartitionIndependent("gl_DrawIDARB"));
    static_assert(!DrawPartitionIndependent("gl_VertexID"));
    std::vector<int> targets;
    const std::array<int,2> alternate{21,22};
    const auto get = [&](int i) { return alternate[i]; };
    assert(ResolvePackAttachments(std::vector<int>{1,0}, 2, 2, get, targets));
    assert((targets == std::vector<int>{22,21}));
    assert(!ResolvePackAttachments(std::vector<int>{2}, 2, 2, get, targets));
    assert(!ResolvePackAttachments(std::vector<int>{1,1}, 2, 2, get, targets));
    const std::vector<int> written{0,1};
    const auto mask = PackFlipMask<2>(written, std::map<int,bool>{{1,false}});
    assert(mask[0] && !mask[1]);
    std::cout << "Iris shadow target routing, flips, particle order and draw eligibility checks passed\n";
}
