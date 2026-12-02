# Shared terrain section visibility and lossless position packing

This update changes Perlin only. The Conduit dependency is unchanged.
Regenerate the shader pack and the optional DX12 work graph when building.
No new environment variables are required.

## Terrain bandwidth

Eligible stock/bundled terrain uses a 20-byte vertex layout (RGBA16_FLOAT
position, RGBA8_UNORM color, RG16_FLOAT UV, RGBA8_UNORM packed light/tile).
DX12/Vulkan must report vertex-format support for the half formats. Every
position component and UV must round-trip exactly through binary16, with
nonzero subnormals rejected. Nonrepresentable coordinates, including
fractional geometry at large world coordinates, keep the existing 24-byte
UV-packed or 28-byte compact layouts; external/Java shader layouts remain
unchanged. Failure to allocate the new pool falls back to the old pools.
The first extra layout page is limited to 16 MiB except when a mesh needs
more, to avoid reserving a full default page for a small eligible set.
The regular, counted indirect, fixed indirect, CPU and shadow draw paths
select the layout by the actual vertex stride. Translucent sort centers
are calculated from the original source vertices, never decoded as float32
from the half-position layout. Payload bandwidth falls 16.7% relative to
24-byte vertices or 28.6% relative to 28-byte vertices, only for eligible
geometry. More layout pools and pipeline variants can offset the savings.

## GPU culling

The unchanged 80-byte record ABI now groups layer records of one section
contiguously. The low byte of caveBit keeps its old index/sentinel; the
high bits contain the section layer count at the group head and zero at
continuations. The optional work graph and flat cull path mask the cave
index appropriately. Chunk rows flag whether they contain shared sections.
Grouped camera culling computes coarse visibility and late Hi-Z tests
once per shared section rather than once per layer. Independent visibility
history and draw arguments are retained for every record. The group head
exclusively accesses those visibility words, so no continuation races
its reads/writes. Single-layer rows skip the extra metadata read. Shadow
slice clipping and the flat fallback keep per-record processing.

Frame-slot-local CPU snapshots avoid repeating identical mapped constant
writes/flushes, without reading write-combined memory. Counter clears span
only the streams that can be consumed, using one contiguous fill; a
shadow-only pass clears only its own counter plane.

## Shader work

Stock and Vibrant Visuals nearest atlas sampling skip the adjusted-coordinate
calculation for magnified fragments on power-of-two, point-in-mip atlases
when the adjusted and original tap necessarily occupy the same texel on
all nested mips. A guard excludes coordinates near sampler precision
boundaries and very large coordinates; uncertain, minified, or non-POT
cases retain the original filter. Sun-ray accumulation uses the precomputed
reciprocal of the original fixed 16-tap floating-point weight sum. No
intentional texture or shadow quality, render distance, or effects changes.

Benchmark JSON adds `half_position_vertex_bytes` (allocated pool bytes),
`shared_layer_records_total` (continuation records in eligible grouped
camera-dispatch frames, not a GPU execution count), and
`terrain_param_uploads` (actual constant writes during measurement).

## Verification

All ten existing Conduit CPU/null tests and 25 Perlin GPU submission checks
passed. GCC C++23 with warnings-as-errors compiled the actual terrain core,
mesh store, and tessellator using isolated dependency stubs and the null
backend. The integration test checked all three compact layouts, byte-for-byte
solid vertex readback, translucent sort centers, an inexact-position fallback,
shared layer metadata, prior record streaming tests, and two constant uploads
across 65 stationary frames with two frame slots. The benchmark and existing
vertex packing/greedy meshing tests passed.

50,000 synthetic multi-layer section sets produced identical visibility and
draw decisions: 1,251,250 -> 625,494 coarse tests and 626,709 -> 312,926
Hi-Z tests. Of 100,000 float32 magnification cases, 35,497 passed the guarded
fast-path test and all selected exactly the original texels on nested mips.
10,000 ray normalization cases matched within float32 rounding.
These are modeled work counts, not measured GPU instructions or FPS.
The native shader compiler, complete native client build, and GPU image/FPS
validation remain unavailable in the test environment. Branching overhead,
actual layout eligibility, additional pages and hardware behavior affect gains.
