# PIX 7 terrain optimization

Based on `perlin7.csv` and the PIX 6 round 3 source snapshot. Top-level PIX event EOP duration (not wall-clock frame time): 4.041303 ms. Cutout terrain 2.015781 ms, solid terrain 1.305521 ms, translucent terrain 0.048021 ms, color/depth clears 0.477135 ms. Terrain accounts for 83.37% of the measured sum and 609,438 input triangles. The largest cutout group alone takes 1.615365 ms. The previous capture has different geometry and is not a controlled before/after benchmark.

## Implementation

- Both built-in terrain shader families share one atlas sampling implementation. For guarded magnified POT tiles, point filtering can sample the original UV rather than reconstructing the same addressed texel. Preserve the reconstruction near boundaries, for large UVs and unknown/non-POT mip chains. The sampler and mip calculation are unchanged.
- For rotated-grid supersampling, keep the existing all-taps-equal path and recognize two additional repeated-address patterns, reducing four texture reads to two where two tap pairs provably share the same finer and coarser mip addresses. Preserve the four-term accumulation order; leave ambiguous cases on the original path. This is not a reduction in RGSS quality or number of effective taps.
- Terrain tile IDs are flat varyings in the stock and vibrant terrain bridges. The tessellator encodes the same tile ID at every corner, and merged faces require identical tile IDs. Other varyings and Java/custom pack shaders retain their original interpolation. The stock vertex shader skips distance/fade math only when fog alpha is zero and chunk visibility is exactly one.
- Optional GPU markers distinguish double-sided and culled cutout geometry, late terrain and the depth prepass. The normal non-profiling batching policy is unchanged. Preserve pipeline boundaries and label boundaries in marked captures.
- The known-count indirect path already avoids count buffers by default on physical GPUs. No changes made to counted-indirect selection, culling, depth clears or anti-aliasing policy.
- Include the RenderDragon translator in CMake configure dependencies to regenerate adapters after translator changes.

## Validation

`tests/terrain_atlas_sampling_selftest.py`: 61,704 eligible magnified point cases; 180,000 RGSS cases (108,490 ordinary, 63,313 all-equal, 4,148 X-paired, 4,049 Y-paired). Modeled RGSS reads: 530,061 before versus 513,667 with new pairing, for this deliberately mixed synthetic distribution only. Opt-in flat varying generation checked on both stage interfaces. These are mathematical texture-address tests, not hardware shader comparisons.

Passed existing shader fast-path, filter math and weather generator tests; 100,000 CPU terrain index equivalence cases; 50,000 distant terrain-order comparisons; 5,184,000 terrain-bucket record/frame checks; Windows identifier, layering and portability checks.

No Slang compiler or native DX12 GPU was available, so full shader compilation, full Perlin build, screenshot equivalence and GPU performance are unverified. Extra shader branches may cost more than they save on some hardware; compare with the previous implementation in a controlled capture.

## Follow-up capture

Set `PERLIN_GPU_MARKERS=1` in the environment before launching. Capture the same world, camera, render distance, resolution, AA, shader settings and resource pack after terrain streaming settles. Compare `terrain_cutout_double_sided`, `terrain_cutout_culled`, `terrain_solid` and `terrain_depth_prepass` EOP durations and input/vertex/pixel counters. Do not compare capture sums as FPS. Use repeat runs and actual frame-time measurements. No visual settings were reduced.
