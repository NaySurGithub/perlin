# Shader expansion round 2

This is cumulative with the shader expansion and PIX 7 optimization archives.
Use the matching Conduit checkout. No third-party shader source or license is
included. The reference shader packs remain external input.

## Software ray renderer

* A 64-cubed camera-local volume keeps known-empty, unknown, opaque full block,
  lower-slab and upper-slab cells distinct. A verified-empty 4-cubed brick
  suppresses redundant texture reads, while fine DDA arithmetic preserves edge
  and corner handling. This is not an octree and does not skip arithmetic.
* Version/incarnation/availability stamps prevent unrelated world changes from
  triggering a full voxel re-encode. Dirty columns are copied under the level
  lock, then material classification is performed outside it. The GPU texture
  is still uploaded as one 1 MiB image on a changed revision. Changes can be
  coalesced for 250 ms. Missing sections remain unknown.
* Simple opaque Minecraft half slabs use collision-box intersections. Stairs,
  animated geometry, entities, transparent blocks and unknown cells still need
  the raster/SSR fallback. Full block rays sample one representative texture.
* Adaptive quality starts with a 12-block ray budget and only raises it when
  GPU timestamps show headroom. Missing timing data stays on the low setting.
  Users can override with the explicit 12/24/32-block quality presets. This is
  a heuristic, not a guarantee of frame rate.
* At the highest quality, diffuse samples rotate over eight frames when the
  existing temporal upscaler is active. Scene/quality changes invalidate its
  history. No dedicated ray denoiser or independently accumulated ray buffer
  has been implemented. Stable samples are retained without the temporal path.
* Existing tile metadata carries a material hint for selected metal, gemstone
  and ice textures. Both built-in modes use a modest Fresnel/specular term;
  the RTX mode also traces off-screen opaque reflection hits for these solid
  materials. Ordinary terrain and foliage avoid extra ray work. These are
  filename-based material hints, not MER/LabPBR texture-map support.

## Java packs

The source loader discovers .tcs and .tes, expands and reports their include
errors, and scans their resource usage. Tessellation is rejected at the Java
translation boundary rather than quietly dropping stages. Conduit accepts
native tessellation stages on D3D12/Vulkan, but that does not make the GLSL
translator or mesh topology conversion support tessellation yet.

Legacy gnormal/composite aliases allocate the matching color buffers. Custom
sampler lookups honor program, stage and global precedence. Unknown samplers
log a diagnostic and receive a dummy texture instead of silently aliasing
colortex0. Setup/geometry/tessellation stages participate in usage discovery.
The velocity uniform now receives player simulation velocity instead of zero.
The implementation still does not provide every Iris/mod-specific binding.

Source-expansion checks using unpacked copies of the supplied packs, default
settings, world0/world-1/world1, and the real ProgramSet/Include loader:

| Pack | Expanded stage instances | Include failures | Required feature gap |
| --- | ---: | ---: | --- |
| Derivative 26.4 Pre2 | 259 | 0 | TESSELLATION_SHADERS (3 tessellated program instances) |
| RTXPathTracing 2 | 54 | 0 | none detected by this check |
| Vibrant Java | 162 | 0 | none detected by this check |

These are source expansion counts, NOT native compilation, frame render, or
GPU pipeline success. Directory loader used; the standalone test linked a ZIP
loader stub because the full application dependencies are unavailable here.

## One-build validation plan

1. Use the matching Conduit branch/checkout and configure Perlin normally.
2. Build the existing `jshader_check` target and run the three packs against
   it (quoted paths, adjust for your build folder):

   ```powershell
   python tools/shader_pack_preflight.py "<build>/jshader_check.exe" "<packs>/Vibrant-Java(1).zip" "<packs>/RTXPathTracing_2.zip" "<packs>/Derivative-26.4_pre2 (1).zip"
   ```

   Derivative is expected to report unsupported tessellation. The checker
   exercises translation to SPIR-V/HLSL/MSL, not live GPU PSO creation.
3. Test the normal renderer, Vibrant Visuals, and Path-Tracing (RTX) in the same
   world. Cover opaque blocks, half slabs, glass, water, foliage, entities,
   moving camera, teleport, resource-pack reload and chunk streaming. Check
   both fixed Low and Adaptive; collect PIX timings with GPU markers enabled.
4. Capture lossless PNGs of matching Java-reference and built-in Vibrant
   Visuals scenes (same camera, resolution, time, weather, exposure, temporal
   warmup, packs and render distance). Compare paired filenames using:

   ```powershell
   python tools/compare_shader_frames.py reference-pngs perlin-pngs
   ```

   The tool reports RGB MAE, PSNR and the fraction of pixels differing by more
   than 24 in any channel, and generates difference/heatmap images. It is not
   a substitute for a perceptual or geometric comparison. No reference render
   frames were available for a real pixel comparison in this pass.

## Verification performed

* Conduit CPU/null-only configuration, build, all 25 registered tests.
* C++ ray volume encoding, brick classification and adaptive quality tests.
* C++ syntax-only ray scene check against the real level/block headers.
* 20,000 original grid comparisons plus 20,000 hierarchical/slab comparisons
  against analytic AABB intersections; 436,512 -> 270,098 modeled texel reads
  (38.1% fewer) on the latter sparse-scene fixture. This is not GPU time or FPS.
* Java capability and shader usage tests, supplied pack source expansion.
* Shader fast-path mathematical tests, architecture/portability/SDK checks.
* Synthetic PNG comparison fixture.

Unverified: complete Perlin build, native Slang/glslang compilation, D3D12 and
Vulkan native tessellation paths, actual GPU performance, other GPU backends,
Clang 18 formatting, exact Vibrant Java appearance. Hardware acceleration
structures/dispatch, full Iris compatibility, dedicated ray denoising, actual
entity intersections, and full PBR material maps remain follow-up work.
