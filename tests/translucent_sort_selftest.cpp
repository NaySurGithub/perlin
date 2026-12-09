#include "client/systems/renderer/gpu/TranslucentSort.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <numeric>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); std::abort(); } } while (0)
using namespace perlin::gpu;

int main() {
    std::mt19937 rng(187245);
    std::vector<QuadSortKey> keys;
    std::vector<uint32_t> scratch;
    uint64_t oldWords = 0, newWords = 0;
    for (uint32_t step = 0; step < 20000; ++step) {
        const uint32_t n = 4 + rng() % 256;
        const uint32_t stride = 1 + rng() % 32;
        std::vector<uint32_t> original(n * stride);
        std::iota(original.begin(), original.end(), 1u);
        auto actual = original, simulatedGpu = original, expected = original;
        keys.resize(n);
        // Random permutations, many ties, already sorted, and small local
        // inversions representative of a camera moving past adjacent quads.
        for (uint32_t i = 0; i < n; ++i)
            keys[i] = {step % 4 == 0 ? float(rng() % 16) : float(n - i), i};
        if (step % 4 >= 2) {
            const uint32_t i = rng() % (n - 1);
            std::swap(keys[i].first, keys[i + 1].first);
        }
        auto reference = keys;
        std::sort(reference.begin(), reference.end(), [](const auto& a, const auto& b) {
            return a.first > b.first || (a.first == b.first && a.second < b.second);
        });
        bool moved = false;
        for (uint32_t i = 0; i < n; ++i) {
            std::copy_n(original.begin() + reference[i].second * stride, stride, expected.begin() + i * stride);
            moved |= reference[i].second != i;
        }
        const auto span = SortQuadKeys(keys);
        CHECK(keys == reference);
        CHECK(bool(span) == moved);
        PermuteQuadSpan(actual.data(), stride, keys, span, scratch);
        CHECK(actual == expected);
        if (span) {
            CHECK(span.end <= n && reference[span.first].second != span.first && reference[span.end - 1].second != span.end - 1);
            std::copy_n(actual.begin() + span.first * stride, span.Count() * stride,
                        simulatedGpu.begin() + span.first * stride);
            oldWords += n * stride;
            newWords += span.Count() * stride;
        }
        CHECK(simulatedGpu == expected);
    }
    QuadSpan merged;
    merged.Include({4, 8}); merged.Include({}); merged.Include({20, 24}); merged.Include({2, 5});
    CHECK(merged.first == 2 && merged.end == 24);
    CHECK(newWords < oldWords);
    std::printf("20000 exact permutation and upload comparisons; %llu -> %llu words\n",
                static_cast<unsigned long long>(oldWords), static_cast<unsigned long long>(newWords));
}
