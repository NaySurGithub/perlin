// DeviceTuner: per-device selection between equivalent render paths.
#include "client/systems/renderer/gpu/DeviceTuner.hpp"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>

using perlin::gpu::DeviceTuner;
using perlin::gpu::Tunable;
using perlin::gpu::TunerSample;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    }

    // Runs frames with a 3-frame readback latency. `costOn/costOff` are the
    // GPU times of the two paths; `noise` adds uniform jitter.
    struct Sim {
        DeviceTuner tuner;
        std::deque<std::pair<TunerSample, double>> inflight;
        std::mt19937 rng{7};
        int decisions = 0;
        bool Frame(uint64_t scene, bool fallback, double costOn, double costOff, double noise, bool canMeasure = true) {
            tuner.BeginFrame(scene, canMeasure);
            const bool on = tuner.Choose(Tunable::TerrainPrepass, true, fallback);
            std::uniform_real_distribution<double> j(-noise, noise);
            inflight.emplace_back(tuner.Sample(), (on ? costOn : costOff) + j(rng));
            if (inflight.size() > 3) {
                auto [s, ms] = inflight.front();
                inflight.pop_front();
                if (s && tuner.Observe(s, ms)) ++decisions;
            }
            return on;
        }
    };
}

int main() {
    {
        // The alternative is clearly faster: two agreeing trials switch to it.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 3000; i++) s.Frame(1, false, 5.0, 7.0, 0.2);
        Check(s.tuner.Decided(Tunable::TerrainPrepass), "decides when one path is faster");
        Check(s.tuner.Value(Tunable::TerrainPrepass), "picks the faster (on) path");
    }
    {
        // The default is faster: it is confirmed, never switched.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 3000; i++) s.Frame(1, true, 7.0, 5.0, 0.2);
        Check(s.tuner.Decided(Tunable::TerrainPrepass), "confirms a faster default");
        Check(!s.tuner.Value(Tunable::TerrainPrepass), "switches off when off is faster");
    }
    {
        // Equal cost with noise: never leaves the default.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 6000; i++) s.Frame(1, true, 6.0, 6.0, 0.5);
        Check(s.tuner.Value(Tunable::TerrainPrepass), "noise does not switch away from the default");
    }
    {
        // A camera that never holds still: no trial completes, default kept,
        // and during trials the path alternates only while stable.
        Sim s;
        s.tuner.SetDevice("dev");
        for (int i = 0; i < 3000; i++) s.Frame(static_cast<uint64_t>(i / 10), false, 5.0, 7.0, 0.1);
        Check(!s.tuner.Decided(Tunable::TerrainPrepass), "unstable view does not decide");
        Check(!s.tuner.Value(Tunable::TerrainPrepass), "unstable view keeps the default");
    }
    {
        // Unmeasurable frames (no timestamps / another trial) never test.
        Sim s;
        s.tuner.SetDevice("dev");
        bool flipped = false;
        for (int i = 0; i < 2000; i++) flipped |= s.Frame(1, false, 5.0, 7.0, 0.1, false);
        Check(!flipped, "no alternate path on unmeasurable frames");
    }
    {
        // Unsupported alternative: always the fallback.
        DeviceTuner t;
        t.SetDevice("dev");
        bool any = false;
        for (int i = 0; i < 500; i++) {
            t.BeginFrame(1, true);
            any |= t.Choose(Tunable::TerrainPrepass, false, false);
        }
        Check(!any, "unsupported path is never selected");
    }
    {
        // Unsupported paths must remain off even with an on-by-default policy
        // or a cached positive decision from a previous driver/renderer path.
        DeviceTuner t;
        t.SetDevice("dev");
        t.SetBucket(3);
        t.Load("dev|3|terrain-prepass=1\ndev|3|world-fill=1\n");
        t.BeginFrame(1, true);
        Check(!t.Choose(Tunable::TerrainPrepass, false, true), "unsupported path ignores stored on decision");
        Check(!t.Value(Tunable::TerrainPrepass), "unsupported path reports off");
        Check(!t.TrialActive() && !t.Sample(), "unsupported path is not measured");
        t.BeginFrame(1, true);
        Check(t.Choose(Tunable::TerrainPrepass, true, false), "stored decision retained for supported path");
        Check(t.Save().find("world-fill") == std::string::npos, "obsolete fill decision discarded");
    }
    {
        DeviceTuner t;
        t.SetDevice("dev");
        t.BeginFrame(1, true);
        Check(!t.Choose(Tunable::TerrainPrepass, false, true), "unsupported path ignores on default");
        TunerSample pending;
        for (int i = 0; i < 100 && !pending; ++i) {
            t.BeginFrame(1, true);
            t.Choose(Tunable::TerrainPrepass, true, true);
            pending = t.Sample();
        }
        Check(t.TrialActive() && bool(pending), "trial has a pending sample");
        t.BeginFrame(1, true);
        Check(!t.Choose(Tunable::TerrainPrepass, false, true), "becoming unsupported turns path off");
        Check(!t.TrialActive() && !t.Sample(), "unsupported frame aborts active trial");
        Check(!t.Observe(pending, 1.0), "late result from aborted trial is ignored");
    }
    {
        // Persistence: decision is stored per device and resolution bucket and
        // other devices' lines survive a save.
        Sim s;
        s.tuner.SetDevice("devA");
        s.tuner.SetBucket(3);
        s.tuner.Load("devB|3|terrain-prepass=1\n");
        for (int i = 0; i < 3000; i++) s.Frame(1, true, 7.0, 5.0, 0.1);
        const std::string saved = s.tuner.Save();
        Check(saved.find("devB|3|terrain-prepass=1") != std::string::npos, "other devices preserved");
        Check(saved.find("devA|3|terrain-prepass=0") != std::string::npos, "own decision stored");
        DeviceTuner fresh;
        fresh.SetDevice("devA");
        fresh.SetBucket(3);
        fresh.Load(saved);
        fresh.BeginFrame(9, true);
        Check(!fresh.Choose(Tunable::TerrainPrepass, true, true), "stored decision applied on next launch");
        DeviceTuner other;
        other.SetDevice("devA");
        other.SetBucket(5);
        other.Load(saved);
        other.BeginFrame(9, true);
        Check(other.Choose(Tunable::TerrainPrepass, true, true), "other resolution bucket uses its own default");
    }
    {
        // Late or missing readbacks abandon the trial without deciding.
        DeviceTuner t;
        t.SetDevice("dev");
        for (int i = 0; i < 1000; i++) {
            t.BeginFrame(1, true);
            t.Choose(Tunable::TerrainPrepass, true, false);
        }
        Check(!t.Decided(Tunable::TerrainPrepass), "no decision without timings");
        Check(!t.Observe(TunerSample{12345, 0}, 1.0), "stale sample rejected");
    }
    Check(DeviceTuner::BucketFor(1920, 1080) != DeviceTuner::BucketFor(3840, 2160), "1080p and 4K differ");
    Check(DeviceTuner::BucketFor(1920, 1080) == DeviceTuner::BucketFor(1920, 1200), "similar sizes share a bucket");
    if (failures) return EXIT_FAILURE;
    std::puts("device_tuner_selftest: ok");
    return 0;
}
