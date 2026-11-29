#include "client/ui/draw/MeshLifetime.hpp"
#include <iostream>
#include <unordered_set>
#include <cstdlib>
using namespace perlin;
using namespace perlin::ui::draw;
int main() {
    std::unordered_set<uint32_t> alive;
    uint32_t id=0; size_t created=0;
    auto release=[&](uint32_t h){if(alive.erase(h)!=1)std::abort();};
    auto upload=[&](std::vector<Batch>& b){for(auto& x:b)if(!x.mesh){x.mesh=++id;alive.insert(id);++created;}};
    std::vector<Batch> current;
    for(int tick=0;tick<10000;++tick){
        std::vector<Batch> next(31);
        for(size_t i=0;i<next.size();++i){
            next[i].vertices.push_back({float(i),0,0,0xffffffff,0,0});
            next[i].indices={0};
        }
        next[0].vertices[0].x=float(tick); // only one mesh actually changes
        ReconcileMeshes(current,next,release);
        upload(next); current=std::move(next);
        if(alive.size()!=31)return 1;
    }
    if(created!=10030)return 2;
    ReleaseMeshes(current,release);
    if(!alive.empty())return 3;
    std::cout<<"10,000 scene replacements: max 31 active meshes, 0 after close, "<<created<<" uploads (vs 310,000)\n";
}
