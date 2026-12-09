# PIX capture follow-up

The CPU and GPU work reductions below target the captured skinning, terrain,
fullscreen and indexed-draw workloads. None of these changes selects a lower
render resolution, disables a graphics feature or changes the frame cap.

- On native DX12/Vulkan, GPU skinning groups jobs with the same input model,
  vertex count and frame-ring buffer. The compute dispatch's Y dimension
  selects the job; each job retains its own pose, lighting and output range.
  If a batch cannot be bound or its pipeline is unavailable, record individual
  dispatches instead. `PERLIN_NO_SKIN_BATCH=1` uses the individual path.
- Small models (up to 192 vertices, 4096 vertices per frame) use the established
  CPU pose path with exact-input reuse for bounded poses. These are workload
  heuristics, not an empirically tuned CPU/GPU crossover. Set
  `PERLIN_GPU_ENTITIES=1` or `PERLIN_GPU_SKINNING=1` to bypass the new budget.
- For compatible built-in direct indexed draws, base vertex, first index and
  first instance express aligned offsets without rebinding the buffer view.
  Custom shaders and indirect draws retain their original submission.
  `PERLIN_NO_DIRECT_DRAW_OFFSETS=1` bypasses normalization.
- On native timestamp-capable devices, stable terrain views can compare the
  heuristic occlusion setting with its opposite using paired ABBA blocks.
  Warmup frames are excluded; timestamps are read only when a frame slot is
  recycled. A change must win both comparisons and exceed 0.15 ms and 10%.
  Changed scene keys discard stale results. Whole graphics-timeline timing
  includes other rendering work, so moving cameras, changing geometry and
  noisy samples must not be treated as controlled performance experiments.
  `PERLIN_NO_OCCLUSION_TUNING=1` retains the original heuristic; explicit
  `PERLIN_OCCLUSION`/`PERLIN_NO_OCCLUSION` settings retain their priority.
- When a built-in spatial upscaler is followed only by the ordinary final
  dither pass, write the last filter directly to the compatible UNORM screen
  target, simulating the eliminated intermediate's quantization. Temporal AA,
  bloom, blur, custom packs, mod post effects and incompatible formats retain
  their separate passes. `PERLIN_NO_POST_FUSION=1` restores the separate pass.
  Hardware pixel-diff validation is still required.
- Built-in terrain shaders avoid dynamic-light evaluation at maximum block
  light and bypass the mip logarithm when the footprint is already mip zero.

The `renderer_cost_selftest` tests the portable grouping, offset, timing
selection, fusion gates and terrain math. It does not compile or run a GPU
shader. The matching Conduit revision independently caches native DX12
pipeline and root argument state across graphics and compute bind points.

Measure actual GPU timings with the same replay/camera, resolution, resource
packs, render distance and settings, after warming the pipelines. Compare
median and tail latency, draw/dispatch counts, image differences and CPU
frame time. In PIX, the `entity skinning` label identifies the skinning pass.
Use the opt-outs one at a time to isolate regressions. No new FPS figure or
full native/CI pass is claimed by this update.
