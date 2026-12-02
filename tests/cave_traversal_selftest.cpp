#include "client/systems/renderer/gpu/CaveTraversal.hpp"
#include <random>
#include <cstdio>
using namespace perlin::gpu;
struct OldMove { int x,z,s; uint8_t dir,dirs; };
int main(){
    std::mt19937 rng(8675309); cave::Scratch scratch;
    std::vector<uint32_t> got,want;
    uint64_t oldCount=0,newCount=0;
    for(unsigned t=0;t<32768;++t)for(unsigned e=0;e<6;++e){
        unsigned mask=0;
        for(unsigned d=0;d<6;++d){if(d==e)continue;auto a=std::min(e,d),b=std::max(e,d);if(t&(1u<<(a*(11-a)/2+b-a-1)))mask|=1u<<d;}
        if(cave::ExitMask(uint16_t(t),e)!=mask)return 1;
    }
    for(int test=0;test<3000;++test){
        int w=test?1+int(rng()%12):33,d=test?1+int(rng()%12):33,h=test?1+int(rng()%12):24;
        int sx=int(rng()%w),sz=int(rng()%d),ss=int(rng()%h);
        auto cols=size_t(w)*d;std::vector<uint16_t> bits(cols*h);std::vector<uint8_t> entered(cols*h,0);
        for(auto& b:bits)b=test%5==0?cave::kAll:test%5==1?0:uint16_t(rng()&cave::kAll);
        auto at=[&](int x,int z,int s){return (size_t(z)*w+x)*h+s;};
        auto conn=[&](int x,int z,int s){return bits[at(x,z,s)];};
        want.assign(cols,0);want[size_t(sz)*w+sx]|=1u<<ss;
        constexpr int dx[]={0,0,0,0,-1,1},dy[]={-1,1,0,0,0,0},dz[]={0,0,-1,1,0,0};
        std::vector<OldMove> moves;
        for(unsigned dir=0;dir<6;++dir)moves.push_back({sx,sz,ss,uint8_t(dir),uint8_t(1u<<dir)});
        for(size_t head=0;head<moves.size();++head){
            auto m=moves[head];int x=m.x+dx[m.dir],z=m.z+dz[m.dir],s=m.s+dy[m.dir];
            if(x<0||x>=w||z<0||z>=d||s<0||s>=h)continue;
            unsigned e=m.dir^1u;auto& done=entered[at(x,z,s)];if(done&(1u<<e))continue;done|=uint8_t(1u<<e);
            want[size_t(z)*w+x]|=1u<<s;
            for(unsigned dir=0;dir<6;++dir){if(dir==e||(m.dirs&(1u<<(dir^1u))))continue;
                auto a=std::min(dir,e),b=std::max(dir,e);if(!(conn(x,z,s)&(1u<<(a*(11-a)/2+b-a-1))))continue;
                moves.push_back({x,z,s,uint8_t(dir),uint8_t(m.dirs|(1u<<dir))});}
        }
        cave::Traverse(w,d,h,sx,sz,ss,conn,scratch,got);
        if(got!=want||scratch.moves.size()>moves.size())return 2;
        oldCount+=moves.size();newCount+=scratch.moves.size();
        if(!test)std::printf("33x33x24 open grid: %zu -> %zu queue entries; %zu -> %zu bytes of entry payload\n",moves.size(),scratch.moves.size(),moves.size()*sizeof(OldMove),scratch.moves.size()*sizeof(cave::Move));
    }
    if(cave::Fits(100000,1,1)||cave::Fits(10000,10000,32)||cave::Fits(1,1,33)||!cave::Fits(33,33,24))return 3;
    std::printf("3000 traversals and 196608 masks: exact visibility; %llu -> %llu queue entries\n",(unsigned long long)oldCount,(unsigned long long)newCount);
}
