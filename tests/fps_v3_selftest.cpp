#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/gfx/MeshPlaneChannels.hpp"
#include "client/systems/renderer/gpu/InstanceCoalescing.hpp"
#include "client/systems/renderer/gpu/UniformStore.hpp"
#include "client/systems/renderer/RangeAllocator.hpp"
#include <cassert>
#include <iostream>
#include <random>
using namespace perlin;
struct Draw {
    uint64_t pipeline=1, uniformChunk=1, uniformOffset=0, textures=1, vertices=1, vertexOffset=0,
             indices=1, indexOffset=0, indexType=1, first=0, count=6, instances=1, instanceOffset=0;
    uint32_t indirectDraws=0, countBuffer=0, instanceCount=1;
    bool scissor=false;
    struct { int x=0,y=0,width=0,height=0; } rect;
};
int main() {
    std::mt19937 rng(20261202);
    for (int i=0;i<500000;++i) {
        int16_t at[6],a[6],b[6],other[6],oa[6],ob[6];
        int dx=rng()%16,dy=rng()%16;
        for(int k=0;k<6;++k) { at[k]=rng()%256; a[k]=oa[k]=int(rng()%511)-255; b[k]=ob[k]=int(rng()%511)-255; other[k]=at[k]+dx*a[k]+dy*b[k]; }
        if(i%3==1) ++other[rng()%6];
        if(i%3==2) ++oa[rng()%6];
        assert(mesh::ContinueChannels(at,a,b,other,oa,ob,dx,dy)==(i%3==0));
    }
    gpu::UniformStore u;
    conduit::program_info p{32,{{"a",0,16},{"b",16,16}}};
    const auto& binder=u.For(p,0);
    assert(u.Revision(binder)==0);
    u.Vec4("a",1,2,3,4); auto rev=u.Revision(binder); assert(rev>0);
    u.Vec4("unrelated",4,3,2,1); assert(u.Revision(binder)==rev);
    u.Vec4("a",1,2,3,4); assert(u.Revision(binder)==rev);
    u.SetI("b",123); assert(u.Revision(binder)>rev);
    uint8_t actual[32]; u.Write(binder,actual);
    float f[4]={1,2,3,4}; assert(!std::memcmp(actual,f,16));
    int n=123; assert(!std::memcmp(actual+16,&n,4));
    for(int i=20;i<32;++i) assert(!actual[i]);
    Draw x,y; y.instanceOffset=160;
    assert(gpu::CanCoalesceInstances(x,y,160));
    y.textures++; assert(!gpu::CanCoalesceInstances(x,y,160)); y.textures--;
    x.scissor=y.scissor=true; y.rect.x=1; assert(!gpu::CanCoalesceInstances(x,y,160)); y.rect.x=0;
    y.instanceOffset++; assert(!gpu::CanCoalesceInstances(x,y,160)); y.instanceOffset--;
    x.instanceCount=2; y.instanceOffset=320; assert(gpu::CanCoalesceInstances(x,y,160));
    y.indirectDraws=1; assert(!gpu::CanCoalesceInstances(x,y,160));
    RangeAllocator arena(128); uint32_t o;
    assert(arena.BestFitSize(32)==128); assert(arena.Alloc(32,o)&&o==0); assert(arena.Alloc(32,o)&&o==32);
    arena.Free(0,32); assert(arena.BestFitSize(32)==32); assert(arena.BestFitSize(33)==64);
    std::cout<<"500,000 SIMD plane comparisons; uniform byte/revision, instance ordering and best-fit checks passed\n";
}
