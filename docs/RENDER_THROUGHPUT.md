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

## Optional native paths

The following are opt-in because their relative speed and driver behavior depend on the device. Set environment variables to `1` before starting Perlin; **unset** them to disable (these flags follow Perlin's existing presence-based convention).

| Environment flag | Behavior |
| --- | --- |
| `PERLIN_ASYNC_UPLOADS` | Use a dedicated copy queue when the device advertises dedicated copy and GPU-side waits (Vulkan/DX12). Only explicitly marked never-used GPU vertex/index buffers enter this path. Existing/live/overlapping destinations, unsupported states, and small total batches use the graphics queue. |
| `PERLIN_PARALLEL_RECORDING` | Implies async uploads. Vulkan can record independent fresh destination groups on persistent Conduit workers. DX12 remains serial for resource state tracking. |
| `PERLIN_GPU_FIXED_CULL` | Allows the existing `chunk_cull` compute shader to generate fixed-slot indirect terrain commands when compact-count culling cannot be selected. Requires compute and multi-draw support, built-in rendering, and no GPU safe mode. Translucent terrain remains CPU sorted. |
| `PERLIN_NO_INDIRECT_MERGE` | Disables the additional built-in draw merging. |
| `PERLIN_NO_PASS_FUSION` | Disables the additional built-in pass fusion. |
| `PERLIN_NO_PIPELINE_CACHE` | Disables the new persistent cache path. |

The fresh upload scheduler uses a separate mapped transfer allocation per frame slot, and retains at most 64 MiB of that staging storage per slot. It avoids reading write-combined graphics upload memory on the CPU by staging fresh writes in CPU memory. It acquires a graphics command list before submitting copies, signals a fence on the copy queue and submits a GPU-side graphics wait/ownership acquisition. Frame-slot reuse waits for all submitted queues via Conduit. Parallel copy recording touches disjoint destination buffers; the shared staging source is immutable. Validation-enabled devices use the normal upload path. This is not a scheduler for arbitrary texture or live-buffer updates. Graphics acquisition precedes the consuming main graphics submission, so copy work can overlap earlier GPU work, but not arbitrary independent passes within that main submission.

The fixed-slot path has no GPU count readback or compact-count limit; it is an experimental alternate path, not a guarantee that it will outperform the existing CPU or compact paths on all devices. It does not replace existing Hi-Z or GPU shadow culling.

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
