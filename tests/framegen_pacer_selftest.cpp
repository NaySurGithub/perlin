#include "client/systems/renderer/FrameGenPacer.hpp"
#include "client/systems/renderer/gpu/FrameGenQuality.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>
#include <vector>

using namespace perlin;
using Clock = FrameGenPacer::Clock;
using namespace std::chrono_literals;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }
}

int main() {
    using P = FrameGenPacer;
    Check(P::BudgetTotal(4, 5.0, 0.2, 144) == 1, "skip when real frames fill display");
    Check(P::BudgetTotal(4, 16.7, 0.7, 144) == 2, "2x budget on 144 Hz at 60 real FPS");
    Check(P::BudgetTotal(4, 25, 0.7, 144) == 3, "3x budget on 144 Hz at 40 real FPS");
    Check(P::BudgetTotal(4, 33.0, 0.7, 144) == 4, "4x budget on 144 Hz at 30 real FPS");
    Check(P::BudgetTotal(4, 16.7, 3.0, 144) == 1, "reject expensive synthesis");
    Check(P::BudgetTotal(4, 50.0, 0.2, 144) == 1, "reject very low real FPS");
    Check(P::BudgetTotal(4, 16.7, 0.7, 60) == 1, "60 fps display cap remains independent");
    Check(P::BudgetTotal(4, std::numeric_limits<double>::quiet_NaN(), 0.7, 144) == 1,
          "nonfinite timing rejected");
    {
        P p;
        Check(p.RecommendTotal(4, 144) == 1, "warmup uses real frames only");
        for (int i = 0; i < 4; ++i) p.RealFrame(Clock::now(), 1, 16.7);
        Check(p.RecommendTotal(4, 144) == 2, "recommendation uses observed work");
        const auto now = Clock::now();
        p.RealFrame(now, 4, 16.7);
        int calls = 0;
        const int shown = p.Pump(now, [&](int i, int total, double phase) {
            Check(i == 1 && total == 2 && phase == 0.5, "uncapped generation is one midpoint, not a burst");
            ++calls;
            return true;
        });
        Check(shown == 1 && calls == 1 && p.GeneratedShown() == 1, "generated present counted once");
        Check(p.Pump(now, [&](int, int, double) { ++calls; return true; }) == 0,
              "no stale generation after cycle");
    }
    {
        P p;
        p.RealFrame(Clock::now(), 3, 20);
        const int shown = p.Pump(Clock::now(), [](int, int, double) { return false; });
        Check(shown == 0 && p.GeneratedShown() == 0, "refused present is never counted");
        p.RealFrame(Clock::now(), 1, 20);
        Check(p.Pump(Clock::now() + 100ms, [](int, int, double) { return true; }) == 0,
              "disabled generation never sleeps or presents");
    }
    {
        P p;
        for (int i = 0; i < 4; ++i) p.RealFrame(Clock::now(), 1, 20);
        const auto anchor = Clock::now();
        p.RealFrame(anchor, 4, 20);
        std::vector<double> phases;
        std::vector<int> indices;
        const int shown = p.Pump(anchor + 100ms, [&](int index, int total, double phase) {
            Check(total == 4, "idle-window multiplier preserved");
            phases.push_back(phase);
            indices.push_back(index);
            return true;
        });
        Check(shown == 3 && indices == std::vector<int>({1, 2, 3}), "spaced idle slots in order");
        if (phases.size() == 3)
            Check(phases[0] <= phases[1] && phases[1] <= phases[2] && phases[2] <= 0.75,
                  "bounded monotonically increasing extrapolation");
    }
    {
        P p;
        for (int i = 0; i < 4; ++i) p.RealFrame(Clock::now(), 1, 16.7);
        const auto anchor = Clock::now();
        p.RealFrame(anchor, 2, 16.7);
        p.Pump(anchor, [](int, int, double) { std::this_thread::sleep_for(8ms); return true; });
        Check(p.RecommendTotal(4, 144) == 1, "blocking backend enters cooldown");
        for (int i = 0; i < 90; ++i) p.RealFrame(Clock::now(), 1, 16.7);
        Check(p.RecommendTotal(4, 144) == 2, "retry after cooldown");
    }
    {
        P p;
        for (int i = 0; i < 4; ++i) p.RealFrame(Clock::now(), 1, 16.7);
        p.ObserveGeneratedGpuMs(4.0);
        Check(p.RecommendTotal(4, 144) == 1, "GPU-bound generation enters cooldown");
        for (int i = 0; i < 90; ++i) p.RealFrame(Clock::now(), 1, 16.7);
        p.ObserveGeneratedGpuMs(0.5);
        Check(p.RecommendTotal(4, 144) == 2, "GPU cost budget recovers after cooldown");
        const auto anchor = Clock::now();
        p.RealFrame(anchor, 2, 16.7);
        Check(p.Pump(anchor + 1ms, [](int, int, double) { return true; }) == 0,
              "generation cannot fit short capped idle window");
        p.RealFrame(anchor, 2, 16.7);
        Check(p.Pump(anchor - 1ms, [](int, int, double) { return true; }) == 0,
              "missed capped deadline must not trigger uncapped synthesis");
    }
    static_assert(gpu::FrameGenFlowTile(1920, 1080, true) == 8);
    static_assert(gpu::FrameGenFlowTile(1920, 1080, false) == 4);
    static_assert(gpu::FrameGenFlowTile(7680, 4320, true) == 12);
    using gpu::FrameGenMotionUsable;
    Check(FrameGenMotionUsable(.015, .12, 0), "ordinary motion usable");
    Check(!FrameGenMotionUsable(0, 0, 0), "don't count a static duplicate as synthesis");
    Check(!FrameGenMotionUsable(.5, .01, 0), "reject abrupt turn");
    Check(!FrameGenMotionUsable(.01, 2, 0), "reject teleport");
    Check(!FrameGenMotionUsable(.01, .01, .05), "reject discontinuous FOV");
    Check(!FrameGenMotionUsable(0, std::numeric_limits<double>::infinity(), 0), "reject invalid motion");
    using gpu::FrameGenConsecutive;
    Check(FrameGenConsecutive(5.0, 5.0, 5.016), "history captured from immediately preceding real frame");
    Check(!FrameGenConsecutive(0.0, 5.0, 5.016), "no uninitialized history");
    Check(!FrameGenConsecutive(4.9, 5.0, 5.016), "skip history after a missing frame");
    Check(!FrameGenConsecutive(5.0, 5.0, 5.1), "skip history after a long stall");
    Check(!FrameGenConsecutive(5.0, 5.0, 4.99), "reject time discontinuity");
    std::printf("%s\n", failures ? "framegen pacer selftest FAILED" : "framegen pacer selftest ok");
    return failures ? 1 : 0;
}
