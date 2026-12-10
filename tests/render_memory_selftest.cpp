#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/RangeAllocator.hpp"
#include "util/ReusableObjectPool.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include <cassert>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <random>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace perlin;

// Independent bitmap oracle: smallest adequate free run, then lowest address.
static void AllocatorTest() {
    constexpr uint32_t cap = 4096;
    RangeAllocator a(cap);
    std::vector<uint8_t> used(cap);
    std::vector<std::pair<uint32_t, uint32_t>> live;
    std::mt19937 rng(314159);
    for (unsigned step = 0; step < 30000; ++step) {
        if (!live.empty() && (rng() & 1)) {
            size_t i = rng() % live.size();
            auto [off, n] = live[i];
            a.Free(off, n);
            std::fill_n(used.begin() + off, n, 0);
            live[i] = live.back();
            live.pop_back();
        } else {
            uint32_t n = 1 + rng() % 97, off = 0;
            uint32_t best = cap + 1, where = cap;
            for (uint32_t i = 0; i < cap;) {
                if (used[i]) {
                    ++i;
                    continue;
                }
                uint32_t start = i;
                while (i < cap && !used[i])
                    ++i;
                if (i - start >= n && i - start < best) {
                    best = i - start;
                    where = start;
                }
            }
            const bool ok = a.Alloc(n, off);
            assert(ok == (where != cap));
            if (ok) {
                assert(off == where);
                std::fill_n(used.begin() + off, n, 1);
                live.emplace_back(off, n);
            }
        }
        assert(a.FreeTotal() == std::count(used.begin(), used.end(), 0));
    }
    for (auto [off, n] : live)
        a.Free(off, n);
    assert(a.Unused() && a.FreeBlocks() == 1 && a.LargestFree() == cap);
    a.Free(0, 100);
    a.Free(cap - 1, 2);
    assert(a.FreeTotal() == cap && a.FreeBlocks() == 1);
    std::cout << "30,000 randomized allocator operations match bitmap oracle\n";
}

// Fragmented workload: alternating 4/64-element allocations, release every
// small span, then repeatedly allocate a large tail span and free it.
static void AllocatorBench() {
    constexpr uint32_t n = 12000, cap = n * 68 + 8192;
    RangeAllocator a(cap);
    std::vector<uint32_t> smallOffsets;
    std::map<uint32_t, uint32_t> firstFit;
    uint32_t off = 0;
    for (uint32_t i = 0; i < n; ++i) {
        assert(a.Alloc(4, off));
        smallOffsets.push_back(off);
        assert(a.Alloc(64, off));
    }
    for (uint32_t x : smallOffsets) {
        a.Free(x, 4);
        firstFit[x] = 4;
    }
    firstFit[n * 68] = 8192;
    uint64_t probes = 0;
    auto start = std::chrono::steady_clock::now();
    for (unsigned j = 0; j < 5000; ++j) {
        for (auto const& [o, len] : firstFit) {
            ++probes;
            if (len >= 256) {
                assert(o == n * 68);
                break;
            }
        }
    }
    auto mid = std::chrono::steady_clock::now();
    for (unsigned j = 0; j < 5000; ++j) {
        assert(a.Alloc(256, off));
        assert(off == n * 68);
        a.Free(off, 256);
    }
    auto end = std::chrono::steady_clock::now();
    std::cout << "Fragmented arena: " << probes
              << " linear range probes; indexed allocations+frees 5000; baseline search ms "
              << std::chrono::duration<double, std::milli>(mid - start).count()
              << ", indexed allocate/free ms " << std::chrono::duration<double, std::milli>(end - mid).count()
              << "\n";
}

static void IdTest() {
    FrameIdSet ids;
    std::unordered_set<uint32_t> ref;
    std::mt19937 rng(42);
    for (unsigned round = 0; round < 300; ++round) {
        ids.Clear();
        ref.clear();
        for (unsigned i = 0; i < 4000; ++i) {
            const uint32_t x = rng() % 2000;
            assert(ids.Insert(x) == ref.insert(x).second);
        }
        assert(ids.Insert(UINT32_MAX) == ref.insert(UINT32_MAX).second);
    }
    std::cout << "1,200,000 frame ID inserts match unordered_set\n";
}

static void Build(Tessellator& t, unsigned side, bool retain) {
    t.Begin();
    t.Reserve(side * side);
    t.EnterSection(0);
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    const float uv[4][2] = {{0, 0}, {1.f / 128, 0}, {1.f / 128, 1.f / 128}, {0, 1.f / 128}};
    for (unsigned z = 0; z < side; ++z)
        for (unsigned x = 0; x < side; ++x) {
            const float a = x, b = z;
            const float v[4][3] = {{a, 0, b}, {a, 0, b + 1}, {a + 1, 0, b + 1}, {a + 1, 0, b}};
            t.AddQuad(v, c, uv, false, 0, 15);
        }
    t.End(retain);
    t.ComputeBounds();
}
static void PoolTest() {
    ReusableObjectPool<Tessellator> pool(4, 16u << 20);
    Tessellator ref;
    const Tessellator* previous = nullptr;
    for (unsigned i = 0; i < 120; ++i) {
        auto m = pool.Acquire();
        if (previous)
            assert(previous == m.get());
        Build(ref, 16, false);
        Build(*m, 16, true);
        assert(m->Vertices().size() == ref.Vertices().size());
        assert(std::memcmp(m->Vertices().data(), ref.Vertices().data(),
                           ref.Vertices().size() * sizeof(Vertex)) == 0);
        for (int l = 0; l < kRenderLayerCount; ++l)
            assert(m->Indices(static_cast<RenderLayer>(l)) == ref.Indices(static_cast<RenderLayer>(l)));
        m->packStamp = 123;
        m->packVertices.assign(128, 7);
        previous = m.get();
        auto consumer = m;
        m.reset();
        assert(pool.RetainedBytes() == 0);
        consumer.reset();
        assert(pool.RetainedBytes() && pool.RetainedBytes() <= (16u << 20));
    }
    auto obj = pool.Acquire();
    obj->Begin();
    assert(obj->packStamp == 0 && obj->packVertices.empty());
    obj.reset();
    struct Dummy {
        std::vector<char> bytes;
        size_t RetainedBytes() const noexcept { return bytes.capacity(); }
    };
    ReusableObjectPool<Dummy> concurrent(8, 1u << 20);
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&] {
            for (int j = 0; j < 10000; ++j) {
                auto p = concurrent.Acquire();
                p->bytes.resize(16384);
                p->bytes[0] = 42;
            }
        });
    for (auto& th : threads)
        th.join();
    assert(concurrent.RetainedBytes() <= 1u << 20);
    std::shared_ptr<Dummy> late;
    {
        ReusableObjectPool<Dummy> dying(2, 1024);
        late = dying.Acquire();
        late->bytes.resize(2048);
    }
    late.reset();
    std::cout
        << "120 identical pooled/unpooled tessellations, 80,000 cross-thread leases, and late-release test passed\n";
}
int main() {
    AllocatorTest();
    AllocatorBench();
    IdTest();
    PoolTest();
}
