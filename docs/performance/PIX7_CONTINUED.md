# PIX 7 continued optimization

This pass builds on the previous PIX 7 archive. No new capture was available. The earlier capture showed terrain as the primary cost, especially cutout terrain; it is not an end-to-end frame-time benchmark.

## Terrain upload and submission

- Specialize the ordinary 28-byte terrain vertex gather. Adjacent quads are checked once for a valid contiguous range, then copied using compile-time-sized transfers. Rotated quads, clipped indices, incomplete index groups, 48-byte vertices, half formats and arbitrary extension strides retain their respective semantics.
- Validate the face-group count sums once when an uploaded section is constructed. CPU selection and GPU terrain record creation reuse the result. A section without prepared metadata retains the validation fallback. Use a 64-bit sum so invalid metadata cannot wrap into a false match. The same culling masks, layer eligibility and ordering remain in use.

## Shader and attachment changes

- Bind the exact tile dimension alongside its reciprocal for a known power-of-two atlas. The common nearest sampler can multiply UVs by that dimension; unknown and non-power-of-two atlas layouts retain division. Existing sampling guards remain.
- In the stock terrain vertex bridge, skip the chunk fade ramp when the fade is complete; skip the cylindrical fog distance when fog alpha is zero. Clip coordinates are unchanged. The shader math tests model finite inputs, not native hardware compilation or texture filtering.
- Match optimized clear metadata to the existing fixed black/opaque post attachment clear and white shadow attachment clear. This is an allocation hint to the backend, not a change to recorded clear values, attachment contents, or clear frequency. Dynamic fog-color clears still use their actual colors and may not match the hint.

## Local verification

- `terrain_upload_fastpath_selftest`: 100,000 randomized edge cases including flipped/invalid indices, empty vertex spans, short index groups and output guards; 500,000 layer-level face-split comparisons with overflow cases.
- The same test compares the previous generic 28-byte gather against the specialized path using 65,536 output vertices, 80 iterations per sample, seven interleaved samples. Median batch times in the local release build: 10.2452 ms vs 8.12427 ms (20.7% less CPU time). This is a synthetic upload preparation benchmark, not an FPS improvement or a GPU measurement.
- `terrain_lossless_selftest`, `terrain_atlas_sampling_selftest.py`, `shader_fast_paths_selftest.py`, `world_clear_selftest.py`, layering, portability and Windows identifier checks passed. The atlas test now includes 100,000 float32 POT coordinate and fog/fade comparisons.
- Full Perlin linking, native Slang compilation, GPU rendering, and exact clang-format-18 verification were not run. A new capture with the same scene and settings is required to quantify GPU improvements.
