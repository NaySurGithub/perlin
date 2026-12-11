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

## Not changed, with reasons
- Animated atlas uploads: one D3D12 copy can write only one subresource
  (one mip of one layer), so 85 changed tiles x 5 mips is 428 copies. Removing
  them needs either a compute scatter into the atlas or shader-side frame
  selection. Both change shaders and need native validation first.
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
- `custom_sky_selftest` still passes.
- The renderer translation units syntax-check against Conduit and perlin-api.

Not verified here: the slang shader pack (no compiler available in this
environment), D3D12/Vulkan execution and real GPU timings. Build the shader
pack and capture the same scene with AA on and off.
