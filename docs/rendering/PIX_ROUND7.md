# PIX follow-up, round 7: clouds and anti-aliasing

Based on the `perlin5` capture (D3D12, 1920x1080, direct-to-screen frame, about
8.2 ms summed top-level GPU time).

| Work | GPU time | Notes |
|---|---|---|
| Opaque terrain, near + far streams | 2.55 ms | far stream: 337 of 444 draws produce no pixels |
| Animated atlas uploads (428 `CopyTextureRegion`) | 2.20 ms | about 5 µs per copy; animation-tick frames only |
| Loose draws | 1.13 ms | includes one 73k-triangle cloud draw (0.22 ms, 2.8k pixels) |
| Terrain occlusion (Hi-Z + late cull) | 0.41 ms | first Hi-Z dispatch 0.32 ms |
| Clears (colour 0.36, depth 0.17 + 0.06) | 0.59 ms | swapchain colour clear to the fog colour |

## Changes

### Clouds: draw only blocks inside the frustum
`BuildCloudMesh` now records each cell's face range. Each frame,
`CloudCullBlocks` tests the mesh in 4x4-cell blocks against the sky frustum (one
block unit of padding), and `AppendVisibleCloudIndices` writes the original
indices of the faces in possibly visible blocks, in mesh order. The draw uses
that list when it removes at least a quarter of the mesh. The list is uploaded
only when the visible block set or the mesh changes, into one index buffer
sized to the largest visible set.

Output is unchanged: dropped faces are entirely outside a clip plane, so they
produce no fragments, and the kept triangles keep their original indices and
order (blending depends on it). Custom resource packs and Java shader packs
keep the previous path.

### Anti-aliasing: geometry edges only
The built-in post pass now binds the world depth. Reversed-Z depth is affine in
screen space across a plane, so inside one face its second difference is zero
up to rounding; at creases and silhouettes it is not. The edge filter runs only
where the relative second difference exceeds 1e-4. Texture detail inside a face
(block textures, text) is never filtered, so there is no texture smearing.
Because of that, geometry edges get a stronger filter: contrast thresholds
0.0312 / 0.063 (was 0.025 / 0.10) and the full subpixel blend (0.75, was 0.35).
The AA quality slider still sets the edge search length. There is no history
and no jitter, so no ghosting.

Java shader packs, Java-pack upscaling and custom post programs keep the
previous luma-only filter (`perlinEdgeAA`, same tuning as before).

### Animated atlas: one compute dispatch per mip instead of 428 copies
One D3D12 copy writes only one subresource (one mip of one layer), so 85
changed tiles x 5 mips was 428 `CopyTextureRegion` calls, about 2.2 ms on
every animation tick. `UpdateAtlasRegion` now hands the per-mip rectangles to
`Gpu::ScatterTexture`. At the start of the frame they are packed into one ring
buffer slice per (atlas page, mip) and written by `atlas_scatter.slang`: one
8x8x1 thread group per 8x8 block, with Z indexing the rectangle. That makes
about 5 dispatches per tick, with a barrier to `shader_write` before them and
back to `shader_read` after.

The output is bit-identical to the copies: each byte b is written as b/255 to
an RGBA8 UNORM texel, which converts back to b exactly.

Ordering is preserved. A texture with pending copies, or a new write that
overlaps a pending scattered rectangle, makes that texture's scattered writes
fall back to ordinary copies in submission order. Any other `WriteTexture` to
the texture does the same.

The scatter runs only on D3D12 and Vulkan with compute, ring storage, 16-byte
push constants and RGBA8 storage support. Otherwise atlas pages are made
without storage usage and the copies stay exactly as before. That covers
GLES, WebGPU, D3D11, a pack without the program, and a pipeline that fails to
build. Set `PERLIN_NO_TEXTURE_SCATTER=1` to force the copies.

WGSL cannot write rgba8 storage textures read-write, so the program carries
`// conduit:targets spirv,dxil`. The Conduit packer change in this round
honours that line. With an older packer, `PerlinShaders.cmake` leaves the file
out of packs that include wgsl.

The atlas pages gain storage usage where the scatter is on. On some GPUs this
can turn off colour compression for those textures. Compare sampling cost in
the terrain pass before and after.

### Java shader packs
- Animated tiles: `JavaPack::UpdateTile` now goes through `Gpu::ScatterTexture`
  as well. Before, a pack frame paid for the copies twice: 5 for the engine
  atlas plus 5 for the pack atlas, per tile. The pack atlas is a plain 2D
  texture, so the scatter now accepts `tex2d` at layer 0 and writes it through
  a one-layer array view. D3D12 and Vulkan both allow that view. The same
  fallbacks apply.
- Clouds: pack clouds keep their full vertex buffer and draw only the vertex
  ranges of blocks inside the frustum. The block test is the same padded one
  as the built-in clouds, and the ranges are joined to at most 32 across the
  smallest gaps. Every kept face is drawn, in its original order, so blending
  is unchanged, and culling never re-uploads vertices. The whole mesh is
  skipped when it is off screen. Pack clouds do not cast shadows, so the
  shadow pass is unaffected.
- Not applicable: the depth-guided edge AA. A Java pack writes its final
  image itself, and the engine post pass does not run on it.
- Still off for packs, by design: indirect-draw merging (packs may read the
  draw ID), stage fusion, GPU/fixed terrain culling and vertex relocation.
  Each would change what a pack's own passes see.

## Not changed, with reasons
- Colour clear: this frame renders to the swapchain, which has no optimized
  clear value. The earlier background-fill experiment regressed and stays off.
- Opaque prepass on D3D12: still restricted to stock Vulkan (round 6).

## Verification
- `cloud_cull_selftest` (new): 3 render distances x fast/fancy x
  above/inside/below x 24 random views. Checks that cell ranges tile the mesh,
  that the compacted list is the original list with whole faces removed, that
  every removed face is outside one clip plane in double precision, and that an
  all-visible grid reproduces the original index buffer exactly. Passes with
  GCC and Clang, and under ASan/UBSan.
- `texture_scatter_selftest` (new): byte -> /255 -> byte round trip for all
  256 values, 200 random rounds comparing batched scatter against sequential
  copies (also split at 7 jobs per batch), and the overlap rules. Passes with
  GCC and Clang, and under ASan/UBSan.
- Conduit `shader_variants_test` covers the new `conduit:targets` line. The
  CMake fallback was checked against both the old and the new packer.
- `cloud_cull_selftest` also checks the Java-pack face ranges for each view at
  limits of 1, 3, 32 and unlimited: ascending, disjoint, within the mesh,
  within the limit, covering every kept face, and exact when unlimited.
- `uwp_packaging_selftest` passes. Its LevelDB fixture now includes the
  Perlite `SessionInternal.hpp` that `PerlinPerlite.cmake` reads.
- `custom_sky_selftest` still passes.
- The renderer translation units syntax-check against Conduit and perlin-api.

Not verified here: the slang shader pack (no compiler available in this
environment), D3D12/Vulkan execution and real GPU timings. Build the shader
pack, turn on the D3D12 debug layer or Vulkan validation for one run, and
capture the same scene: the animation-tick frames should show a handful of
`texture scatter` dispatches and no per-tile copies.
