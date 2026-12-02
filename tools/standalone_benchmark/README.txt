PERLIN STANDALONE BENCHMARK SUITE
=================================

You do not need a compiler, Go, Python or additional runtime to run the benchmark
runner. You do need a working, prebuilt Perlin executable that supports the
--benchmark, --benchmark-warmup, --benchmark-path and --benchmark-out options.
The runner does not contain or compile the game itself.

Windows x64 (most Intel/AMD PCs): double-click PerlinBenchmark.exe.
Windows on ARM: double-click PerlinBenchmark-arm64.exe.
Linux: choose the executable matching your CPU and chmod +x if needed.

1. Launch your normal Perlin build at least once to download game assets.
2. Close the game and other GPU-heavy apps. Plug in laptops/handhelds.
3. Run the benchmark and enter the path to your existing Perlin executable.
4. Optionally enter a second, older executable to compare builds. Accept the
   terms prompt only if you agree to the game's applicable terms.
5. Choose quick or thorough. Keep the game focused; do not resize its window.
6. Open report.html in the newly created Perlin-Benchmark-* folder. Attach
   results.json and the relevant run's console.log/perlin.log when reporting issues.

Quick: 25-second warmup, 20-second recording, one run per scene/backend.
Thorough: 45-second warmup, 60-second recording, three repeats, alternating order.
Both use the same seed, render distance, game settings and stationary/flight
scenes. Windows defaults to auto, D3D12, D3D11 and Vulkan. The runner does not
assume that every backend is available on your device. Failed/fallback runs
are reported and excluded from comparable aggregates. New v2 engine reports
include actual effective distance, focus, scale, shader readiness, and raw
frame times. V3 additionally reports the actual GPU-cull, occlusion, cached-cull,
and asynchronous-cull frame counts and final allocated terrain vertex/index
bytes (including packed-layout pages). V3 runs in GPU safe mode are rejected.
Legacy v1 reports are accepted with a weaker-validation warning. Hardware
capability selection is not overridden, and diagnostic environment variables
from the caller are not inherited.

Example PowerShell (from this directory):
.\PerlinBenchmark.exe -exe 'C:\Games\Perlin\Perlin.exe' -backends auto,d3d12,d3d11,vulkan -scenes still,flight -seconds 30 -warmup 45 -rounds 2 -distance 8 -accept-terms

Use -help to see optional baseline, output, resolution, shader pack, worker count,
mesh cache, upload budget and stage profiling arguments. Extra profiling may
change timing. Actual window framebuffer sizes are recorded; mismatched sizes
are not compared. Memory is process working-set/RSS sampling, not GPU VRAM.

Safety: each run gets an isolated data directory, shared read-only asset snapshot,
fresh disposable benchmark world, no copied sign-in credentials, mods, personal
settings, or existing worlds. The copied snapshot is normally deleted when the
runner finishes. Reports retain settings and game logs, so review logs before
sharing. Keep adequate disk space for game asset copies. The original game's
options and worlds should not be changed by the runner; only use compatible
builds honoring PERLIN_DATA_DIR. Do not run another instance simultaneously.

Validation: the Go unit tests and a mock-game end-to-end launch/report test ran
on Linux; Windows binaries are cross-compiled, not executed on Windows here.
The new engine's full Windows/Wasm build was not available. No device FPS was
fabricated. This tool compares installed builds and cannot measure the new
source until a compatible Perlin executable has been built.
