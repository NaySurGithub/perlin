// StreamingPacer: chunk-upload budget learned from frame-time spikes.
#include "client/systems/renderer/StreamingPacer.hpp"

#include <cstdio>
#include <cstdlib>
#include <random>

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    };
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> jitter(-0.3, 0.3);
    {
        // Uploads that spike the frame shrink the budget, never below the floor.
        perlin::StreamingPacer p;
        for (int i = 0; i < 100; i++)
            p.Observe(8.0 + jitter(rng), false, true);
        for (int i = 0; i < 100; i++)
            p.Observe(i % 2 ? 8.0 : 16.0, i % 2 == 0, true);
        check(p.Scale() <= perlin::StreamingPacer::kMin + 1e-9, "spiking uploads back off to the floor");
        check(p.Spikes() > 0, "spikes counted");
    }
    {
        // Smooth uploads with a backlog grow the budget, up to the ceiling.
        perlin::StreamingPacer p;
        for (int i = 0; i < 100; i++)
            p.Observe(8.0 + jitter(rng), false, true);
        for (int i = 0; i < 5000; i++)
            p.Observe(8.0 + jitter(rng), true, true);
        check(p.Scale() >= perlin::StreamingPacer::kMax - 1e-9,
              "smooth uploads with backlog grow to the ceiling");
    }
    {
        // No backlog: the budget does not grow for nothing.
        perlin::StreamingPacer p;
        for (int i = 0; i < 100; i++)
            p.Observe(8.0, false, false);
        for (int i = 0; i < 2000; i++)
            p.Observe(8.0, true, false);
        check(p.Scale() == 1.0, "no growth without queued uploads");
    }
    {
        // Small relative changes on a fast machine are not spikes (1 ms absolute floor).
        perlin::StreamingPacer p;
        for (int i = 0; i < 100; i++)
            p.Observe(2.0, false, true);
        for (int i = 0; i < 200; i++)
            p.Observe(2.9, true, true);
        check(p.Spikes() == 0, "sub-millisecond differences are not spikes");
    }
    {
        // Pauses and loading screens are ignored.
        perlin::StreamingPacer p;
        for (int i = 0; i < 100; i++)
            p.Observe(8.0, false, true);
        p.Observe(900.0, true, true);
        check(p.Scale() == 1.0 && p.Spikes() == 0, "long pauses ignored");
    }
    {
        perlin::StreamingPacer p;
        check(p.Fits(65536, 0.2) && !p.Fits(1, 0.0), "unknown cost still respects deadline");
        p.RecordUpload(65536, 0.8);
        check(!p.Fits(32768, 0.6) && p.Fits(65536, 0.9), "reserve measured cost before submitting");
        check(p.Fits(65537, 0.1), "independent size buckets");
        p.RecordUpload(65537, 3.0);
        p.RecordUpload(1, 900.0);
        for (int i = 0; i < 10; ++i)
            p.RecordUpload(1, 0.1);
        check(p.Fits(1, 0.2) && !p.Fits(131072, 0.3), "recover only the cheaper size");
        p.Reset();
        check(p.Fits(131072, 0.3), "new level forgets upload costs");
    }
    if (failures)
        return EXIT_FAILURE;
    std::puts("streaming_pacer_selftest: ok");
    return 0;
}
