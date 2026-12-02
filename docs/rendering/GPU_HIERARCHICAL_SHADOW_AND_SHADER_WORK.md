# Hierarchical shadow, face emission and shader work

All paths are automatic. This update changes Perlin only; the matching Conduit
source is unchanged. Regenerate the shader pack when building.

## Terrain work

* Pack the seven occupied face groups and total index count into spare bits of
  the existing record flags word. The common all-visible or single contiguous
  range bypasses the general four-run array builder. Empty groups do not split
  runs. Oversized/legacy records retain the general algorithm. The 80-byte
  record ABI, indirect commands, and 16-bit index subdivision remain unchanged.
* Classify a parent chunk against six planes once and retain the mask of
  intersecting planes. Test only those planes for child records. Use a
  parent-wide conservative rounding margin, including large coordinates.
  Cache the cave mask once per chunk rather than once per record.
* Group eligible shadow culling dispatches by chunk, with binary-searched row
  ranges and original record slice clipping. No camera radius or cave test is
  applied to shadows. Small slices and the optional DX12 work graph retain
  their original fallback behavior.
* The adaptive occlusion workload estimate is cached across probe intervals
  when camera, frustum, radius, mesh/cave epochs and culling options are
  unchanged. A changed camera is sampled on the existing cadence. This is
  still a workload heuristic, not a timing-driven feedback controller.
* Greedy meshing rejects incomplete rows before expensive attribute tests,
  uses occupancy lower bounds, and aborts a losing alternative partition.
  The selected rectangles and order remain the same as the previous algorithm
  for pure material/affine-shading predicates.

## Shader work

* Vibrant Visuals evaluates the selected tone-map curve rather than all three;
  the ACES luminance-only endpoint does not evaluate the channel curve.
* Cloud shadow sampling is bypassed when its contribution is zero. Shadow
  cascades share their lazy PCF rotation, and distance thresholds use squared
  lengths. Held-light work is skipped beyond its reach, and zero-density haze
  retains the existing fog color without the optical calculation.
* Post-color skips neutral saturation, gamma, tint, vignette and inversion
  operations in the same order as before; the nonnegative clamp is retained.
  Bloom skips soft-knee arithmetic when both contributions are zero. The
  13-tap downsample, blur, dither and all visible effects remain unchanged.

Benchmark JSON adds `grouped_shadow_rows` (total rows dispatched during the
measurement window) and `occlusion_probe_runs` (actual CPU workload scans).
The existing benchmark runner remains compatible.

## Verification

Tests compiled with GCC C++23 and warnings treated as errors for the isolated
terrain core, benchmark and new CPU regression test. The null-backend tests
exercise buffer uploads and scheduling, not shader execution. All ten matching
Conduit CPU/null tests, 25 GPU submission checks, existing terrain/packing
checks, grouped/compact-depth and record/filter differential tests passed.
The new integration test selected 423 grouped shadow rows and performed one
adaptive CPU workload probe over 65 unchanged frames. It verifies actual
record metadata and shared cave-slot correspondence.

Synthetic models: 30,000 rectangle grids produced identical sequences with
8,368,645 -> 8,094,609 attribute comparisons; 131,072 face-run cases produced
identical runs with 86,853 fast-path cases; 30,000 shadow row ranges matched
full traversal. In 50,000 hierarchy cases, partial-child plane tests were
1,178,553 -> 478,551, modeled shadow record reads 193,547 -> 92,786, and cave
reads 37,942 -> 5,842. Tone map, cloud shadow, bloom, held light, shadow
distance and post-color models each checked 30,000 cases. These are workload
counts and mathematical comparisons, not measured GPU instructions, FPS,
or native visual equivalence. Extra branching and shared-memory work may
have different costs on different hardware. Native shader compiler, full
client build and hardware benchmarking remain outstanding.
