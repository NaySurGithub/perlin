#include "client/systems/renderer/gpu/UniformStore.hpp"
#include <random>
#include <cstdio>
using namespace perlin::gpu;
int main(){
    UniformStore u; conduit::program_info p{"a",16,{{"a",0,4},{"b",4,4}}},q{"b",16,{{"c",0,4}}},empty{};
    u.For(p,0);u.For(q,1);u.For(empty,2);
    auto a=u.Id("a"),b=u.Id("b"),c=u.Id("c");
    auto rev=[&](int i){return u.Revision(u.For(i==0?p:i==1?q:empty,i));};
    std::mt19937 rng(8675309);uint64_t reused=0,changes=0;
    for(int i=0;i<100000;++i){
        auto old=rev(0),oldQ=rev(1),global=u.Version(); uint8_t before[16],after[16],beforeQ[16],afterQ[16];
        u.Write(u.For(p,0),before);u.Write(u.For(q,1),beforeQ);
        auto n=int32_t(rng()%8);auto which=rng()%3;
        u.SetI(which==0?a:which==1?b:c,&n,1);
        u.Write(u.For(p,0),after);u.Write(u.For(q,1),afterQ);
        if((old==rev(0))!=(std::memcmp(before,after,16)==0))return 1;
        if((oldQ==rev(1))!=(std::memcmp(beforeQ,afterQ,16)==0))return 2;
        if(rev(2)!=0)return 3;
        if(global!=u.Version()){++changes;if(old==rev(0))++reused;}
    }
    u.ForgetBinders();if(!rev(0)||!rev(1))return 4;
    std::printf("100000 uniform edits: %llu actual changes, %llu unrelated writes avoid invalidating program A\n",(unsigned long long)changes,(unsigned long long)reused);
}
