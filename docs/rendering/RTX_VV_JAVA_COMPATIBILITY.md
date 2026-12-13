# RTX, Vibrant Visuals and Java shader compatibility

This cumulative update uses the previous `perlin-shader-continue-round3` source.
Use the already supplied Conduit tessellation round 2 source (the Vulkan
geometry stage API is already implemented there). No Conduit source changes
are required in this revision. No supplied shader-pack source or license was
copied into the implementation.

## Built-in renderers

Vibrant Visuals removes the actual legacy directional shade from each terrain
vertex, rather than estimating that shade from its derivative normal. Its
existing AO and biome tint remain. The default and presets use neutral
saturation; the tone curve compresses out-of-gamut highlights with less hue
shift, and sunlight is reduced. Existing saved settings are not overwritten.
Select a preset or reset the shader settings to compare the new defaults.
Cloud coverage and lighting use a smoother continuous coverage estimate to
reduce the visible per-cell lighting grid.

Experimental RTX has a separate sky shader variant, sun/ambient light values,
neutral linear-light tone mapping and water optics. Cosine-weighted secondary
voxel paths multiply throughput by material reflectance at each intersection
and accumulate emitted/direct radiance. High quality can follow two diffuse
hits. Shadow and distant-reflection fallbacks are retained; the water shader
traces refracted rays into the loaded voxel scene and uses absorption along
the hit distance. The highest ray budget is 48 blocks, clipped by the existing
camera-local 64^3 grid. This is a raster-primary, bounded hybrid renderer, not
full DXR or Minecraft RTX parity. There is no dedicated spatiotemporal
path-tracing denoiser, complete PBR resource-pack support or entity ray
geometry in this update. Existing adaptive quality still limits the work.

## External Java shader packs

- Apply Iris explicit framebuffer flips and virtual pre-pass flips. Allocate
  buffers referenced by flip directives. Preserve the alternate attachment
  during partial writes and reject mismatched/duplicate color attachments.
- Do not silently demote high-precision sampled render targets to RGBA16F.
  Use nearest sampling when supported; diagnose unavailable exact formats or
  non-blendable targets. Replace ONE/ZERO blend state with equivalent writes.
- Preserve vertex AO once, use the packed directional shade, and honor
  `oldLighting` and `separateAo` in Java terrain conversion.
- Fix the default texture sampler alias; retain the legacy SEUS initial
  composite atlas exception while permitting later render-target sampling.
- Translate native triangle-input/triangle-strip-output geometry shaders on
  Vulkan. Link vertex/geometry/fragment interfaces, compile all three stages,
  convert clip space at every EmitVertex, create/bind/release the geometry
  module, and reject unsupported backends/combined tessellation+geometry.
  Geometry programs currently bypass the disk shader cache.
- The supplied SEUS PTGI HRR shadow fragment declares missing varyings. A
  narrowly matched interface compatibility fix reconstructs its water flag
  from the pack's legacy block ID and uses the existing geometry filtering for
  its invalid-volume flag. Other unmatched used varyings still fail linking.

Derivative's previous tessellation path remains in place. Render-target and
AO fixes also apply to Java RTX, Derivative, Super Duper Vanilla, and Vibrant
Java, but none of those complete packs has been rendered or certified here.

## Verification in this environment

- 100,000 randomized terrain color quantization comparisons, plus known AO
  and shade cases.
- Pack frame-work tests, including explicit override flips.
- Exact-format policy tests and built-in settings/material address tests.
- 40,000 independent CPU traversal comparisons with the expanded ray budget.
- Shader filter/fast-path/weather math regressions.
- Three standalone translator/cache CTests, including geometry linkage and
  invalid topology.
- The supplied SEUS shadow sources were include-expanded and preprocessed with
  the default desktop Intel macros. All three translated stages compiled and
  linked through Mesa desktop OpenGL GLSL with combined samplers (descriptor
  set qualifiers removed for the GL validation variant).
- Portability, layering and Windows identifier checks passed.

These are not measurements of FPS or native Slang/SPIR-V execution. Full
Perlin build and native GPU rendering are unverified in this environment.

## Preflight before the full client build

Use the standalone native checker from the existing tessellation instructions
in `docs/JAVA_TESSELLATION_ROUND2.md`. It now also runs the geometry test.
For example, after building the checker:

```powershell
$check = Get-ChildItem build/java-shader-check -Recurse -Filter jshader_check.exe | Select-Object -First 1
& $check.FullName "$env:USERPROFILE\Downloads\SEUS PTGI HRR Test 2.1.zip" -b spirv -d world0 -p shadow
& $check.FullName "$env:USERPROFILE\Downloads\SEUS PTGI HRR Test 2.1.zip" -b spirv -d world0
& $check.FullName "$env:USERPROFILE\Downloads\Derivative-26.3.zip" -b spirv -d world0
& $check.FullName "$env:USERPROFILE\Downloads\RTXPathTracing_2 (1).zip" -b spirv -d world0
& $check.FullName "$env:USERPROFILE\Downloads\superDuperVanilla(2).zip" -b spirv -d world0
```

Run `tools/builtin_shader_preflight.py` with the installed Slang compiler and
existing Conduit checkout for strict native built-in compilation, including
the new RTX sky variant. See `--help` for exact options. Compare vanilla, VV
with reset settings, and RTX Low/Adaptive at the same time, location and
camera angle. Do not infer official RTX visual parity from this preflight.
