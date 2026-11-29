# Memory and rendering throughput optimization

This update starts from the supplied complete Perlin source and carries forward the adaptive worker and renderer changes. Use the separately supplied complete Conduit repository, not the earlier Conduit patch.

## Implementation

- Terrain arena free spans are indexed by address and size. Best-fit selection and coalescing no longer linearly scan fragmented ranges; pages that cannot fit a mesh are skipped.
- The tessellator pool retains reusable vertex/index capacities and returns a builder only after the last consumer releases its lease. Thread-local remapping scratch avoids repeated allocations. Normal non-pooled tessellation retains its original trimming behavior.
- Idle builders and remeshing snapshots have separate byte budgets. Default per-cache limits are 16 MiB on mobile or systems with up to four logical CPUs, 48 MiB on systems with five through eight, and 96 MiB above that. `PERLIN_MESH_CACHE_MIB` overrides each limit (0-512); the combined budget can therefore be twice the specified value. Zero disables retained mesh caches. Active terrain, in-flight work and unrelated caches are not included in these limits.
- Repeated block classification, priority-prefix selection, shared worker sizing, bounded upload queues, stale-world cancellation and hardware-aware backend selection are retained from the previous optimization.
- Shared quad-index data is written directly to staging memory instead of generating a second full index array. The previous valid index buffer survives a failed allocation.
- Frame-local resource IDs use a reusable contiguous hash table rather than node-based sets. Buffer/texture barriers and upload bookkeeping reuse scratch storage, and already sorted ranges avoid re-sorting.
- Staging scratch retention follows ring allocation size (48-256 MiB threshold); oversized allocations may still be needed by active uploads.

These changes intentionally trade bounded reusable memory for reduced allocation and CPU overhead. They do not deliberately reduce geometry, lighting, texture quality, shader effects or render distance. The best-fit allocator's extra index has a cost, and the fragmented-arena benchmark is not a claim of equal speedup for every allocation pattern.

## Build for maximum performance on Windows

Extract the Perlin and Conduit source folders beside each other. From the Perlin directory in a developer PowerShell:

```powershell
cmake --preset windows-clang-cl -DPERLIN_CONDUIT_DIR=../conduit-main -DCONDUIT_LTO=ON
cmake --build build/windows-clang-cl
```

Use the ordinary Release preset, not the fast-build preset (which disables extra optimization and LTO). If perlin-api is present locally, also pass `-DPERLIN_API_SOURCE_DIR=../perlin-api`. Toolchain-supported LTO is used; CMake may disable it if unsupported. Other platforms should use their existing Release configurations.

## Verification

The focused C++ tests can be built as `render_memory_selftest` and `render_workers_selftest` in a configured project. The memory test was also built directly with GCC C++23 and the narrow test BlockLibrary stub, using the production Tessellator.cpp. It verifies exact geometry equality, allocator correctness against a bitmap oracle, frame ID insertion against std::unordered_set, concurrent lease ownership, and safe late release. The worker test checks scheduling and selection equivalence. Raw results are in MEMORY_THROUGHPUT_TEST_RESULTS.txt.

The deliberately fragmented allocator benchmark used 12,000 small free ranges and 5,000 allocation/free cycles. The linear baseline measures search only; the indexed timing includes allocation and free. Do not extrapolate those times to game FPS.

Full Perlin configuration was attempted but stopped when FetchContent could not resolve GitHub for perlin-api. The source portability check passed. The dependency layer checker still reports three pre-existing UI-layer diagnostics; they were not addressed by this rendering pass. Windows DX12/Vulkan, mobile GLES, Raspberry Pi and other real GPU paths have not been built or benchmarked in this environment.

## Device benchmarking

Test the same scene, server, shaders, render distance, resolution and settings. Compare warm median frame time, p95/p99 frame times, 1% low FPS, mesh queue depth, upload time, and process resident memory across the old and new builds. Test each available hardware backend separately; automatic selection is a hardware-aware heuristic, not a measured ranking on every device. Leave the automatic worker defaults initially. On memory-rich machines compare `PERLIN_MESH_CACHE_MIB=128` or `256`; on small devices prefer the defaults and check for swapping. More threads or a bigger cache can hurt when memory bandwidth or GPU memory is the limiting resource.
