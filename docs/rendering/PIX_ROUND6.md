# PIX follow-up, round 6: per-device tuning

Based on the `perlin3` capture (D3D12, 1920x1080, ~7.0 ms summed top-level GPU
time). Where the time went:

| Pass | GPU time | Notes |
|---|---|---|
| Early opaque terrain, near stream (1 ExecuteIndirect, 62 draws) | 1.97 ms | 4.09M pixel-shader invocations for a 2.07M-pixel frame: at least 2x overdraw |
| Translucent terrain (35 runs) | 1.42 ms | 26 runs produce no pixels; cost not explained by its counters |
| Early opaque terrain, far stream (325 draws) | 0.89 ms | 248 draws produce no pixels |
| Clears (colour 0.40, depth 0.24 + 0.13) | 0.78 ms | world colour clear uses the per-frame fog colour |
| Terrain occlusion (HiZ + late cull) | 0.45 ms | first HiZ dispatch 0.36 ms |
| Loose draws (entities, name tags) | 0.75 ms | 431 draws, 378 pipeline switches |

## Principle: measure on the player's device, no switches

New paths in this round are not toggled by environment variables. Paths that
produce the same image but whose speed depends on the GPU are chosen by
`gpu::DeviceTuner` (`DeviceTuner.hpp`):

- While the view is roughly stable, it alternates the two paths in ABBA blocks
  (2 warmup + 3 measured frames per block) using the existing frame timestamp
  readback. No GPU waits are added.
- The alternative wins only if both A/B pairs favour it by at least
  max(0.05 ms, 2%), in two separate trials. Noise never switches away from the
  default.
- One trial at a time, never during the occlusion or CPU/GPU-culling trials,
  frame generation, or on devices without timestamps.
- Decisions are stored in `gpu_tuning.txt` in the data directory, per API,
  vendor:device, driver version and resolution class, reused on the next launch
  and checked again once per session after a long stable period.
- The log line `device tuning: <path> on|off (current X ms, alternative Y ms)`
  records each decision.

Defaults before the first measurement on supported paths: on for immediate-mode
GPUs, off for tile-based GPUs (whose hidden-surface removal already avoids
overdraw). Unsupported paths always use the baseline, even with a cached win.

## Changes

### Terrain fragment cost: opaque depth prepass (tuned: `terrain-prepass`)
Early solid terrain is drawn first with a depth-only program (`terrain_depth`,
`vv_terrain_depth`), then shaded with an equal-or-nearer depth test and no depth
writes, so each visible pixel is shaded once. Both programs compute the clip
position with one shared `precise` function (`rdTerrainClip` in
`rd_common.slang`, `vvTerrainClip` in `vv_terrain_common.slang`, used by the
generator and all terrain vertex shaders), which makes the depth bit-identical.
A layout whose depth or equal-test pipeline is still compiling keeps the
original single pass for that frame. Cutout, translucent and late
(newly-visible) terrain are unchanged. Following the visual regression, the
prepass is enabled only for stock Vulkan until other backends and shader packs
have native pixel-test coverage.

### Bandwidth: background fill instead of the colour clear (removed after regression)
The original experiment was to drop the world colour clear on frames that draw
the stock sky after terrain. The depth-tested replacement was not reliable in
the live renderer: the screen program consumes `u_mvp`, but the fill changed
only view/projection state, and draw preparation can also fail. Undefined colour
pixels can expose an older frame. The world colour clear is now always restored
when requested, including intermediate world targets. The `world-fill` tuning
entry is no longer read. The opaque prepass is temporarily restricted to the
stock Vulkan path; other APIs and custom shader packs use a single opaque pass
until their pixel coverage is validated on native hardware.

### Shader: tonemapper evaluates only the selected curve
`vvTonemap` computed ACES, filmic and soft curves for every pixel and then
selected one. It now branches on the frame-uniform setting. Identical output.

### Chunk streaming: learned upload budget (`StreamingPacer.hpp`)
Mesh uploads already had a time and byte budget derived from frame time. It is
now scaled by a factor learned from the frames themselves: frames that uploaded
are compared with a baseline of frames that did not. A clear spike (>25% and
>1 ms) shrinks the budget by 30% (floor 0.25x). 30 smooth upload frames while
uploads are still queued grow it by 0.05 (ceiling 2x).

### Indirect draw consolidation: skip provably empty near/far streams
With near-first ordering, each solid bucket was submitted twice (near and far
stream) even when all its sections were on one side of the 40-block boundary.
`NearStreamPlan.hpp` repeats the cull shader's test on the CPU with a margin on
both sides and skips submissions that cannot receive a command.

### Molang: query names resolved once
Each `query.*` evaluation hashed the name and then walked a chain of string
comparisons (`anim_time` was about 60 comparisons deep). Query names now
resolve once, at parse time, to a global `molang::QueryCode` stored on the AST
node. `Host::QueryFast` lets hosts switch on it, and the entity host answers the
18 most common queries directly. Other names fall back to the original path.

## Original round 6 verification (before the clear fix)

- `terrain_prepass_gpu_selftest` (new, Vulkan; runs on Mesa llvmpipe here):
  random voxel terrain at large world coordinates, rendered with the real
  `terrain_solid` vertex shader from the shader pack. Results, 0 differing
  pixels in each case:
  - single pass vs prepass + equal-or-nearer;
  - single pass vs strict `equal`;
  - fog clear vs background fill.
  No validation messages.
- `device_tuner_selftest`: convergence, noise immunity, unstable views,
  unmeasurable frames, persistence per device and resolution class.
- `streaming_pacer_selftest`, `near_stream_plan_selftest` (including FMA
  evaluation of the shader test).
- `molang_query_selftest`:
  - fast vs string path over 2,000 random entity states;
  - whole-expression equivalence;
  - a walk-cycle expression goes from 343 ns to 110 ns (this machine).
- Full shader pack (62 programs, SPIR-V/DXIL/HLSL) compiles. `perlin_gpu`
  builds (Vulkan/GLES). Existing renderer self-tests pass.

Not verified here: D3D12 execution, real GPU timings, and the in-game frame.
Capture the same scene again after the tuner logs its decisions (or delete
`gpu_tuning.txt` to re-measure).

## Not changed, with reasons
- Name tags (about 150 tags × 3 draws, 3 pipeline switches each): grouping them
  across tags changes how see-through text from different tags overlaps, so it
  is not an identical-output change.
- Translucent q1159 (1.42 ms with 29k pixels) and the 0.36 ms HiZ dispatch:
  their counters do not explain the time (possibly depth decompression or
  queue effects). They need a per-event timing capture on the same hardware
  before a fix can be chosen.
- Uploads already use the dedicated copy queue automatically (see MULTI_QUEUE.md).

## Frame-clear regression checks

- `world_clear_selftest` checks the actual runtime render-stage clear contract,
  including offscreen, occlusion-split and parallel paths.
- `device_tuner_selftest` rejects unsupported paths even if an earlier stored
  choice or the default is enabled, and rejects late samples from aborted trials.
- `terrain_prepass_gpu_selftest` now also tests a depth-only frame and an empty
  frame on a reused colour target after rendering terrain. Both must contain
  only the fog clear colour. Run this native test with a built shader pack.
