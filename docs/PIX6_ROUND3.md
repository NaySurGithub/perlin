# PIX6 follow-up: terrain submission bounds

This is cumulative with the two preceding PIX6 rounds. No shaders, texture quality, render-distance settings, or depth-clear semantics were changed in this round.

## Changes

- Cache the union of live section bounds and per-axis extrema for each terrain indirect bucket. Stable frames use bounds to classify entirely near or far solid buckets; mixed buckets retain the original section-by-section classification. An unchanged camera and frustum can reuse the previous result.
- Omit a graphics or shadow indirect submission only when a conservative plane test proves that the entire bucket is outside the frustum. The existing GPU culling and occlusion logic still runs; ambiguous, nonfinite, or invalid bounds fail open. This is not a replacement for per-section culling.
- Invalidate the cache whenever the record ranges change, including edits that do not change the count. During streaming, use the previous one-pass planner instead of rebuilding the cache every frame. Rebuild once the records stabilize. Set `PERLIN_NO_BUCKET_FRUSTUM=1` to use the previous planning path for troubleshooting and A/B captures.
- Pad the Java shader-pack zero-source buffer to a complete 32-bit word so Conduit's stricter buffer-fill contract cannot leave trailing bytes uninitialized.

## Validation

`terrain_bucket_bounds_selftest` checked 5,184,000 record/frame combinations, including large coordinates, near/far classifications, edit invalidation, conservative visibility and streaming fallback. `near_stream_plan_selftest` also passed.

The standalone synthetic CPU benchmark uses 192,000 spatially grouped records and 600 moving-camera frames. With identical near/far decisions, the original one-pass algorithm took 2236.540 ms in aggregate (3.7276 ms/frame); the cached update took 4.644 ms (0.00774 ms/frame), plus an initial 8.845 ms cache build. This intentionally favorable stable, large workload is not an in-game frame time or a GPU speedup estimate; mixed buckets and frequent edits reduce the benefit.

Reproduce from the repository root:

```sh
c++ -std=c++23 -O2 -Isrc tools/terrain_bucket_bounds_bench.cpp -o /tmp/terrain_bucket_bounds_bench
/tmp/terrain_bucket_bounds_bench
```

Compare actual native PIX captures under identical camera, render distance, graphics settings and world state, both with and without the override. Pay particular attention to CPU draw preparation, indirect execution counts, shadow draws, and frame-time distributions. Full client compilation and native GPU validation remain necessary.
