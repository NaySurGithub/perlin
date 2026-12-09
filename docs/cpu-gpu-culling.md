# CPU/GPU culling crossover

Small scenes can be cheaper to select on the CPU than to upload visibility
records, dispatch a compute shader, and synchronize an indirect draw. The
renderer uses the existing CPU terrain selection path for at most 256 resident
sections, and stays there until the count exceeds 384. Larger scenes keep the
GPU-driven path when supported. Bounded built-in entity draws use conservative
CPU frustum rejection for up to 512 candidate draws; custom shader draws and
screen-space elements are not rejected by this path. Rendering itself remains
on the GPU. These are initial workload heuristics, not hardware benchmarks.

The existing positive GPU feature overrides (`PERLIN_GPU_CULL=1`,
`PERLIN_OCCLUSION=1`, `PERLIN_GPU_SHADOW_CULL=1`,
`PERLIN_GPU_ENTITY_CULL=1`, `PERLIN_GPU_ENTITIES=1`) bypass the corresponding
size heuristic where the backend supports the feature. Existing feature
availability and disable settings still apply. Terrain selection does not
switch away from an active multi-frame GPU shadow build. When GPU terrain
selection resumes, its records resynchronize from the current mesh store.

## Measuring the crossover

Use the same client revision, graphics backend, render distance, resolution,
resource packs, world, camera trace, and warmed caches for both runs. Disable
VSync, frame caps and frame generation for throughput comparisons. Compare
normal defaults to the forced GPU path. Measure CPU frame time, graphics queue
duration, 1% lows, and streaming frame-time spikes, not just average FPS.
Capture output images or motion from both paths and inspect differences before
accepting an improvement. Include integrated and discrete GPUs from different
vendors. Lower FPS on a given workload is a reason to revisit the heuristic,
not to change visual settings silently.

The supplied two PIX exports showed approximately 4.30 and 3.91 ms of summed
EOP-to-EOP duration for ExecuteIndirect events. They contained 1 and 230 texture
copy commands, respectively. The totals for individual event classes describe
those captures, not exclusive GPU frame time or a prediction of improvement.

For a separate local Conduit checkout configure Perlin with
`-DPERLIN_CONDUIT_DIR=/path/to/conduit`. Use the same Conduit revision when
comparing the Perlin crossover independently of backend changes.
