#include "client/systems/gfx/GreedyRectangles.hpp"
#include "client/systems/renderer/gpu/TerrainFaceSummary.hpp"
#include "client/systems/renderer/gpu/TerrainWorkPolicy.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <random>
#include <vector>
using namespace perlin;
using namespace perlin::gpu;
namespace {
    // Previous unbounded width-first/height-first algorithm for comparison.
    template<class Matches>
    mesh::RectanglePlan Original(std::array<uint16_t,16> rows, Matches matches) {
        const auto build=[&](std::array<uint16_t,16> remaining,bool transpose){
            const auto original=[](int i){return (i%16)*16+i/16;};
            const auto match=[&](int a,int b,int dx,int dy){return transpose?matches(original(a),original(b),dy,dx):matches(a,b,dx,dy);};
            mesh::RectanglePlan plan;
            for(int y=0;y<16;++y)while(remaining[y]){
                const int x=std::countr_zero(static_cast<unsigned>(remaining[y])),cell=y*16+x;
                int w=1,h=1;
                while(x+w<16&&(remaining[y]&(1u<<(x+w)))&&match(cell,cell+w,w,0))++w;
                for(int dy=1;y+dy<16;++dy){int dx=0;while(dx<w&&(remaining[y+dy]&(1u<<(x+dx)))&&match(cell,cell+dy*16+dx,dx,dy))++dx;if(dx<w)break;h=dy+1;}
                const auto mask=static_cast<uint16_t>(((1u<<w)-1u)<<x);
                for(int dy=0;dy<h;++dy)remaining[y+dy]&=static_cast<uint16_t>(~mask);
                plan.rectangles[plan.count++]={static_cast<uint16_t>(transpose?original(cell):cell),static_cast<uint8_t>(transpose?h:w),static_cast<uint8_t>(transpose?w:h)};
            }
            return plan;
        };
        auto base=build(rows,false);if(base.count<2)return base;
        std::array<uint16_t,16> columns{};
        for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)if(rows[y]&(1u<<x))columns[x]|=static_cast<uint16_t>(1u<<y);
        auto alternate=build(columns,true);return alternate.count<base.count?alternate:base;
    }
    struct Run {uint32_t first,count;bool operator==(const Run&)const=default;};
    std::vector<Run> Reference(const std::array<uint32_t,7>& f,uint32_t mask,uint32_t first){
        std::vector<Run> out;bool open=false;
        for(unsigned i=0;i<7;++i){if(f[i]&&(mask&(1u<<i))){if(open)out.back().count+=f[i];else out.push_back({first,f[i]}),open=true;}else if(f[i])open=false;first+=f[i];}return out;
    }
    std::vector<Run> Fast(const std::array<uint32_t,7>& f,uint32_t mask,uint32_t first,bool& used,unsigned& reads){
        const uint32_t flags=TerrainFaceSummary(f,false),total=flags>>8,occupied=(flags>>1)&127u;
        if(!total){reads+=7;return Reference(f,mask,first);}
        uint32_t visible=occupied&mask;if(!visible){used=true;return {};}
        if(visible==occupied){used=true;return {{first,total}};}
        const unsigned low=std::countr_zero(visible),high=std::bit_width(visible)-1;
        const uint32_t middle=((2u<<high)-1u)&~((1u<<low)-1u);uint32_t hidden=occupied&~visible;
        if(middle&hidden){reads+=7;return Reference(f,mask,first);}
        uint32_t count=total;while(hidden){const unsigned g=std::countr_zero(hidden);++reads;if(g<low)first+=f[g];count-=f[g];hidden&=hidden-1;}
        used=true;return {{first,count}};
    }
}
int main(){
    std::mt19937 rng(321123);uint64_t oldMatches=0,newMatches=0;
    for(unsigned t=0;t<30000;++t){
        std::array<uint16_t,16> rows{};std::array<unsigned,256> mat{};
        for(unsigned i=0;i<256;++i){if(rng()%100<20+t%81)rows[i/16]|=uint16_t(1u<<(i%16));mat[i]=t%4==0?rng()%10:t%4==1?rng()%2:t%4==2?(i/16)%4:0;}
        auto same=[&](int a,int b,int,int){return mat[a]==mat[b];};
        const auto old=Original(rows,[&](int a,int b,int dx,int dy){++oldMatches;return same(a,b,dx,dy);});
        const auto next=mesh::GreedyRectangles(rows,[&](int a,int b,int dx,int dy){++newMatches;return same(a,b,dx,dy);});
        if(old.count!=next.count)return 1;
        for(unsigned i=0;i<old.count;++i){const auto a=old.rectangles[i],b=next.rectangles[i];if(a.cell!=b.cell||a.width!=b.width||a.height!=b.height)return 2;}
    }
    if(newMatches>=oldMatches)return 3;
    std::printf("30000 grids, identical rectangle sequence; attribute comparisons %llu -> %llu\n",(unsigned long long)oldMatches,(unsigned long long)newMatches);
    unsigned fast=0,reads=0,totalCases=0;
    for(unsigned i=0;i<128;++i)for(unsigned m=0;m<128;++m){
        std::array<uint32_t,7> faces{};for(unsigned g=0;g<7;++g)if(i&(1u<<g))faces[g]=(1+rng()%50000)*6;
        for(unsigned j=0;j<8;++j){
            // Mix empty, common small, and large index ranges.
            if(j==7&&i)for(auto& f:faces)f*=100;
            bool used=false;unsigned localReads=0;const uint32_t first=(rng()%1000000)*6;
            const auto a=Reference(faces,m,first),b=Fast(faces,m,first,used,localReads);if(a!=b)return 4;
            const uint32_t flags=TerrainFaceSummary(faces,true);if(!(flags&1)||((flags>>1)&127)!=i)return 5;
            ++totalCases;fast+=used;reads+=localReads;
        }
    }
    std::printf("%u face-run cases: identical runs; %u fast-path cases; %u modeled group-count reads vs %u\n",totalCases,fast,reads,totalCases*7);
    struct Row{uint32_t start,count;};
    for(unsigned t=0;t<30000;++t){
        std::vector<Row> rows;uint32_t end=0;for(unsigned i=0,n=rng()%150;i<n;++i){end+=rng()%8;const uint32_t count=1+rng()%32;rows.push_back({end,count});end+=count;}
        uint32_t a=rng()%(end+10),b=rng()%(end+10);if(a>b)std::swap(a,b);
        const auto span=TerrainShadowRows(std::span<const Row>(rows),a,b);
        if(span.first>span.end||span.end>rows.size())return 6;
        for(unsigned i=0;i<rows.size();++i){const auto row=rows[i];const bool ref=a<b&&row.start<b&&row.start+row.count>a;if(ref!=(i>=span.first&&i<span.end))return 7;}
    }
    std::puts("30000 shadow slice row intervals match full traversal");
}
