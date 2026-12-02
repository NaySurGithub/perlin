#include "client/systems/renderer/gpu/TranslucentRanges.hpp"
#include <cstdlib>
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #expr); std::abort(); } } while (false)
#include <cstdio>
#include <numeric>
#include <random>
#include <utility>
using namespace perlin::gpu;
int main() {
    std::mt19937 rng(169123);
    uint64_t oldQuads = 0, newQuads = 0;
    for (unsigned trial = 0; trial < 50000; ++trial) {
        const uint32_t n = 1u + rng()%512u;
        std::vector<std::pair<float,uint32_t>> keys(n);
        for (uint32_t i=0;i<n;++i) keys[i].second=i;
        uint32_t first = rng()%n, end = first+1+rng()%(n-first);
        std::shuffle(keys.begin()+first,keys.begin()+end,rng);
        auto moved = MovedQuadRange(keys);
        for (uint32_t i=0;i<n;++i) {
            bool inside=i>=moved.quad && i<moved.quad+moved.quads;
            CHECK(inside || keys[i].second==i);
            if (inside) CHECK(keys[i].second>=moved.quad && keys[i].second<moved.quad+moved.quads);
        }
        if (moved.quads) {
            CHECK(keys[moved.quad].second!=moved.quad);
            CHECK(keys[moved.quad+moved.quads-1].second!=moved.quad+moved.quads-1);
        }
        std::vector<QuadRange> dirty, out;
        std::vector<bool> expected(n), actual(n);
        for (uint32_t i=0;i<n;) {
            if (rng()%5u==0) {
                uint32_t count=std::min(n-i,uint32_t(1+rng()%8));
                dirty.push_back({i,count});
                for (uint32_t j=i;j<i+count;++j) expected[j]=true;
                i+=count;
            } else ++i;
        }
        first=rng()%n;
        uint32_t count=rng()%(n-first+1);
        PlanTranslucentRanges(dirty,first,count,out);
        CHECK(out.size()<=8);
        uint32_t written=0;
        for (auto range:out) {
            CHECK(range.quads && range.quad>=first && range.quad+range.quads<=first+count);
            written+=range.quads;
            for (uint32_t j=range.quad;j<range.quad+range.quads;++j) {
                CHECK(!actual[j]); actual[j]=true;
            }
        }
        for (uint32_t i=first;i<first+count;++i) CHECK(!expected[i] || actual[i]);
        CHECK(written<=count);
        if (!out.empty()) { oldQuads+=count;newQuads+=written; }
    }
    std::printf("50000 moved permutation and range checks: %llu -> %llu quads in fragmented upload model\n",(unsigned long long)oldQuads,(unsigned long long)newQuads);
}
