# Grouped culling and compact depth pyramids

This update extends the existing automatic renderer paths; no environment
variables, shader quality settings, or Conduit changes are required.

* On eligible Vulkan/DX12 workloads, eight lanes cooperate on each chunk.
  Classify the chunk bounds once, bypass per-section frustum tests when the
  chunk is entirely inside, and skip reading records for rejected chunks.
  Conservative plane margins preserve section-level checks near boundaries.
  The late pass enumerates only live records and consumes early visibility
  bits. Flat dispatch and the optional work graph remain available. Chunk
  tables are sorted by record address and uploaded in dirty spans.
* On unified-memory/integrated Vulkan/DX12 devices, Hi-Z stores two
  conservative 16-bit depth encodings in a 32-bit word. For finite reversed-Z
  depths in [0,1], truncation only decreases the encoded depth; it cannot
  cause additional occlusion relative to full precision. It may retain more
  geometry. Existing full-size allocations may be reused rather than shrunk
  when switching precision or resolution. The full-precision path remains
  for other hardware and allocation fallback. This does not change the scene
  depth buffer, output resolution, or shadow-map precision.
* Cave traversal marks entry faces at enqueue time and preserves FIFO order
  and the first-arrival path mask. Queue entries are eight bytes. Large sparse
  extents fall back to all-visible instead of allocating an enormous grid.
* Camera draw counts and commands remain valid during independent shadow
  updates when camera/mesh/cave inputs are unchanged and Hi-Z is disabled.
* Uniform buffers are cached by the revisions of the reflected members of
  each shader program. Zero-uniform programs reuse a dummy block within a
  frame. Rebuild reflection binders when recreating the backend.
* The first atlas page has a direct sampling path; other pages retain existing
  sampling behavior. Dynamic lighting skips distances that cannot improve
  the current maximum. Vibrant Visuals opaque/cutout fragments that are fully
  fogged or have zero visibility skip lighting and shadow sampling while
  retaining alpha/discard and the existing fog equation. Opaque surfaces with
  no foliage or held-light contribution avoid unnecessary normalization/power.

Benchmark JSON adds `grouped_cull_frames`, `compact_hiz_frames`, and
`hiz_allocated_bytes`. Grouped cull telemetry excludes frames reusing the
camera cull. Depth allocation is the allocated buffer size, not the sum of
all GPU memory. Workload thresholds are heuristics, not measured speedups.

## Validation

The actual C++ GPU core and terrain/mesh store compiled with GCC C++23 and
warnings as errors using isolated dependency stubs and the matching Conduit
null backend. The integration test checks 523 chunk rows / 4163 live records,
streaming removal, shadow-independent reuse, mixed vertex layouts, index
readback, and 1080p packed pyramid allocation (2,765,208 -> 1,382,624 bytes).
The null backend does not execute the shader code.

The new differential tests cover 3,000 cave traversals, all 196,608 entry-face
connectivity masks, 100,000 uniform updates, 1,010 packed depth pyramids,
30,000 grouped frustum cases, 30,000 dynamic-light cases, and 20,000 fog
endpoint cases. The cave test's open 33x33x24 grid used 75,735 rather than
232,377 queue entries; payload was 605,880 rather than 3,718,032 bytes.
All 10 existing Conduit CPU/null tests, the existing GPU submission selftest,
benchmark selftest, terrain arena/work, blur and section connectivity tests
passed. These are synthetic or isolated results, not native performance
measurements. Native shader compilation, full client build, visual parity,
and GPU FPS measurements still require a native toolchain and device.
Regenerate shader packs before using the updated client.
