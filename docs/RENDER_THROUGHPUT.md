# Perlin + Conduit submission throughput

This source is based on the supplied `perlin-main (3).zip`, not an older Perlin branch. The API revision and headless/replay features are unchanged. Build against the matching `conduit-optimized-gpu-driven.zip` checkout (the new `conduit/submission.hpp` and capability fields are required). Conduit remains a separate repository.

## Default improvements

- Existing GPU terrain compaction, frustum/cave/face tests, Hi-Z and shadow culling remain the primary accelerated path. Counted draws use the actual maximum per bucket rather than the slack allocated for growth. A bucket that exceeds the device limit falls back to CPU selection instead of truncating terrain. Allocation and occlusion-split failures also use a fallback.
- Cave visibility uploads compare against the last staged mirror and coalesce nearby changes; new record visibility resets merge intervals rather than sort every individual record index. The per-dispatch barrier array no longer allocates.
- Ordinary uploads use binary search for staging batches and merge consecutive contiguous copies only when source and destination agree. Overlap order is preserved. Batch texture barriers retain conflicting transitions in sequence.
- Built-in indirect submissions merge adjacent ranges with identical pipelines, descriptors, vertex/index/instance buffers, offsets and scissor state. No new merging is applied to custom shader packs or the existing software-renderer counted-draw workaround. Hardware limits are honored.
- Compatible built-in passes with the same attachments may fuse. Clears, discard/load/store requirements, occlusion/copy passes, Hand/Gui boundaries, shader packs and explicit GPU profiling remain separate. MRT attachments are not unnecessarily transitioned to sampled state between draws. Java shader packs get batched barriers but retain their pass order and feedback/storage semantics.
- Java pack terrain commands can be uploaded once per frame and reused across passes (including the optional depth prepass); exact per-page submission boundaries and instance counts are retained.
- Native pipeline-cache files are driver/adapter/shader-pack keyed and validated by Conduit. Content changes of equal byte size are saved; corrupt/stale files are rejected. Native GLES program binaries are enabled when persistent caching is available. Browser binaries are not enabled.

## Automatic native paths

The previous environment-variable opt-ins for asynchronous uploads, parallel recording and fixed-slot terrain culling have been replaced with automatic runtime capability and workload checks. See [automatic multi-queue rendering](rendering/MULTI_QUEUE.md) for current selection, live transfers, scene scheduling, memory reuse and fallback behavior. Existing diagnostic opt-outs for indirect merging, pass fusion and pipeline caching remain available, but no flag is needed for ordinary operation.

## Build and verify

Example on Windows, from the Perlin repository with sibling checkouts:

```powershell
cmake --preset windows-clang-cl-fast -DPERLIN_CONDUIT_DIR=../conduit-main -DPERLIN_API_SOURCE_DIR=../perlin-api-main -DPERLIN_BUILD_TESTS=ON
cmake --build --preset windows-clang-cl-fast
```

If a local preset has no matching build preset, use `cmake --build` with the configure preset's binary directory. Push or pin the matching Conduit source before building against remote `main`.

`gpu_submission_selftest` checks randomized dirty-range and staging lookup equivalence, indirect/copy merge bounds, graphics and dedicated-copy uploads through the actual Perlin GPU core on Conduit's null device, overlapping-write fallback, frame-slot recycling, skipped frames and texture-state ordering. It is registered in CTest when `PERLIN_BUILD_TESTS=ON`. `gpu_features_selftest` and the Conduit CPU/null suite are also relevant. The null backend checks data and ordering, not native driver behavior.

Tested here: GCC release GPU core/submission test and feature selftest, Clang ASan/UBSan on the Perlin GPU core with the release null library, all nine Conduit CTests. Terrain compilation was syntax-checked with a test-only GLM value-type shim (not shipped). Full native configuration failed because `codeload.github.com` could not be resolved when downloading `mcbe_shaders`. Java pack and frame orchestration changes have not been compiled end-to-end here. No claim of measured FPS improvement or pixel-equivalent native output is made.

For FPS testing, compare the same replay or scene, hardware/backend, render distance, shader pack, settings and frame cap, after warmup. Measure median and low-percentile frame times and compare screenshots; test the opt-in paths independently before enabling them together. Parallel scene command recording and fully asynchronous live-buffer/texture scheduling remain future integration work; existing parallel mesh generation is retained.

## Live transfer follow-up

The frame-start live-buffer and sampled-texture scheduler, default texture-region batching, and staging-memory reclamation are described in [LIVE_TRANSFER_OPTIMIZATION.md](LIVE_TRANSFER_OPTIMIZATION.md). This supersedes the earlier statement that all live-buffer/texture transfers are outstanding; arbitrary resource types and full multi-queue render-graph scheduling remain outside the supported path.
