# Renderer worker and backend policy

Base: the supplied Perlin Server Form Entrance Fix source archive. The separate
Conduit patch is intended for its public main checkout as inspected during this
pass. No Conduit source tree is bundled into Perlin.

## Runtime changes

- CPU-affinity-aware logical thread counts on Linux/Android; a common sizing
  policy for mesh jobs, chunk-decode helpers, local world generation and other
  worker pools. Core counts are planning inputs, not a global hard resource cap.
  Independent engine, driver and OS threads still exist. Meshing is background
  priority and is no longer pinned to a subset of Android cores. General work
  retains ordinary priority.
- Prioritized mesh work (four urgent jobs before admitting waiting normal work
  per worker), bounded in-flight jobs (normally twice the mesh worker count),
  nested same-pool ParallelFor protection and fewer completed-job queue copies.
  Stale mesh results cannot erase current-world in-flight markers or populate
  the current generation's reuse cache.
- Filter ready/visible jobs before selecting and sorting the best bounded queue
  prefix. Unselected work stays in the pending map for subsequent scheduling;
  this does not change the requested terrain footprint.
- Byte/time-bounded mesh uploads. One oversized upload is always admitted to
  avoid indefinite starvation. A single GPU upload or queue rebuild can still
  exceed the soft frame-time budget. These are scheduling limits, not a hard
  real-time guarantee. Faster filling can trade off against 1% low FPS.
- Consecutive identical block IDs reuse classification results while meshing.
- Startup Auto uses Conduit's real system probe, draw-heavy workload and output
  dimensions. Each fallback adapter gets its own profile, including queue depth,
  pipeline workers, asynchronous work and staging allocation. The Android
  hard-coded GLES selection is removed. Explicit renderer preferences and the
  existing failure history remain supported.
- Retain useful staging-ring capacity instead of periodically retiring buffers
  that are still needed. Clean up failures while creating rings. Choose a 16 MiB
  initial terrain page on hosts with <=2 GiB RAM, 32 MiB on <=4 GiB, mobile or
  <=4 logical cores, otherwise retain the existing 256 MiB upper target. Existing
  integrated-GPU and actual memory-budget limits can shrink these further. Larger
  individual meshes can require more memory; total resident terrain is not capped
  by the page size.
- The separate Conduit patch removes the categorical GLES penalty, identifies
  common software adapters, sizes compiler workers using host/core information,
  and exposes a pipeline worker limit for Vulkan and D3D12. Metal serializes
  compilation in constrained mode and otherwise uses a concurrent GCD queue.
  It also reduces the suggested staging-ring budget on constrained systems.

No intentional changes to render distance, texture resolution, geometry,
lighting, UI appearance or shader quality. Existing user opt-ins (including
adaptive distance) retain their behavior. Auto is a heuristic, not a measured
winner for every GPU/driver combination.

## Tuning (environment variables, optional)

| Variable | Range | Default |
|---|---:|---|
| PERLIN_MESH_THREADS | 1-64 | host policy |
| PERLIN_DECODE_THREADS | 0-32 | host policy; zero runs decoding on its coordinator |
| PERLIN_GENERATION_THREADS | 1-64 | host policy |
| PERLIN_SHADER_THREADS | 1-16 | host policy |
| PERLIN_MESH_UPLOAD_MIB | 1-128 | 4, 8 or 16 by logical cores/platform |
| PERLIN_WORLD_BUDGET | 0.02-0.5 | 0.12 fraction of target/current frame interval (clamped 0.35-2.5 ms) |

The default desktop/Linux policy (logical cores):

| Cores | Mesh | Decode helpers | Local generation | Upload MiB/frame |
|---:|---:|---:|---:|---:|
| 2 | 1 | 0 | 1 | 4 |
| 4 | 1 | 0 | 1 | 4 |
| 8 | 3 | 1 | 2 | 8 |
| 16 | 7 | 3 | 4 | 16 |
| 32 | 16 | 4 | 8 | 16 |

Use Auto initially. On a Pi compare one vs two mesh workers before increasing
other worker counts. On a desktop test the defaults against modest increases
instead of assuming one worker per logical core will maximize performance.

## Build with the companion patch

Apply the companion patch in your separate Conduit checkout first. See its
README. From the Perlin root, use your existing Release build configuration
with `-DPERLIN_CONDUIT_DIR=../conduit`. If dependencies are also local, supply
`-DPERLIN_API_SOURCE_DIR=../perlin-api` and `-DPERLITE_SOURCE_DIR=../perlite-main`.
Do not treat an older Conduit build as equivalent: Perlin can use the existing
API, but the new scoring and compiler-policy changes require the companion patch.

## Verification

`render_workers_selftest` can be compiled without the graphics dependencies:

    c++ -std=c++23 -O2 -pthread -Isrc tests/render_workers_selftest.cpp -o render_workers_selftest
    ./render_workers_selftest

The standalone run checks 1-256 logical cores, desktop and mobile policies,
invalid overrides, low-memory terrain-page sizes, upload budget decisions,
500,000 work items over pools of sizes 0/1/2/4/8, same-pool nested operations,
and urgent-work fairness. The production queue selection helper returned the
identical top 128 unique-ranked jobs out of 65,536 synthetic candidates using
175,979 comparisons, versus 1,240,166 comparisons for a full sort (GCC 14.2,
libstdc++, fixed shuffled seed). This measures comparison counts, not frame time.
The existing task-group test and portability check passed. The layering check
reported three existing UI dependency diagnostics (the two offending include
files are unchanged from the base archive). The companion Conduit policy test and
patch-anchor validation passed separately on synthetic fixtures.

Full client configuration was attempted with CMake/Ninja, but perlin-api Git
fetch failed because github.com could not be resolved in the execution container.
No complete native build, GPU benchmark, Pi test or driver-level validation was
performed. See `RENDERER_WORKER_TEST_RESULTS.txt`.

## End-to-end performance measurement

See [the existing benchmark mode](../benchmark.md). Use the same resolution,
world seed, resource/shader packs, render distance, graphics settings, worker
settings and power mode. Disable VSync and the FPS cap for throughput tests.
Repeat each backend in alternating order with adequate warmup to avoid shader
compilation and thermal bias. Check the actual renderer in each JSON result:
startup may fall back if the requested API fails.

Example (PowerShell, Windows):

    $env:PERLIN_RENDERER = "auto"
    .\Perlin.exe --benchmark 60 --benchmark-warmup 15 --benchmark-out auto.json
    $env:PERLIN_RENDERER = "d3d12"
    .\Perlin.exe --benchmark 60 --benchmark-warmup 15 --benchmark-out d3d12.json
    $env:PERLIN_RENDERER = "vulkan"
    .\Perlin.exe --benchmark 60 --benchmark-warmup 15 --benchmark-out vulkan.json
    Remove-Item Env:PERLIN_RENDERER

On Linux ARM, compare hardware Vulkan and hardware GLES if both backends are
built and available. Set `PERLIN_PROFILE=1` and `PERLIN_FRAME_STATS=5` for a
separate diagnostic run. Compare average FPS, 1% lows, p99 frame time, hitches,
and chunk fill speed. Choose a manually tested backend if it consistently beats
Auto. An actual device benchmark is required to determine optimal settings.
