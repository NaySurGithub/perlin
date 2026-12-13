# Independent path transport and Java shader pipeline corrections

This revision is based on the preceding RTX/VV/Java compatibility source archive.

The reported images show global corruption, not simply color grading. The changes below address demonstrable pipeline gaps, but are not proof of a rendered fix on Intel Vulkan. Do not treat GLSL translation or CPU regression tests as GPU validation.

* Java shader pipeline: per-pass color mip requests (including legacy aliases), union allocation of requested mip chains, Vulkan color/depth mip generation, full mip chains on read/write feedback snapshots, correct sampler LOD for passes that request them, explicit handling of compute-only passes, retained sampler types through compilation and caching, and typed custom 3D texture lookup. Derivative's atmospheric LUT can be a 3D texture under a colortex name; missing typed resources now fail instead of binding a 2D substitute. Failed required compute or fullscreen passes abort composition rather than treating packed intermediate data as display color. Pending or failed graphics pipelines invalidate partial color history. Native mip generation is currently Vulkan-only and depth mip generation uses nearest filtering.
* Built-in path tracing: independent pt_* terrain, sky, water and shadow programs, settings, radiance environment, color transform and material-dependent secondary-ray throughput. No VV shader includes or VV program selection. Normal raster primary visibility and a bounded 64^3 streamed block volume remain. Up to three secondary intersections are supported; adaptive mode controls cost. This is not full Bedrock RTX: entities, arbitrary transparent/partial geometry, dedicated temporal denoising, hardware acceleration and long-range acceleration structures remain to be implemented. Missing experimental programs fall back to vanilla, not VV. Existing temporal upscaling is not a dedicated path-tracing denoiser.
* VV: continuous cloud density, uniform slab integration, no cell-normal lighting or discontinuous average; toned-down sky/cloud brightness and removal of synthetic normal detail from horizontal surfaces and foliage. Existing saved settings can override defaults; reset the built-in preset when evaluating visual changes.

## Before the full build

Update Conduit first. With the same Slang compiler used by the project, run from Perlin:

```powershell
python tools/builtin_shader_preflight.py --slangc "C:\path\to\slangc.exe" --conduit "..\conduit-main" --targets spirv
```

This revision's preflight compiles the independent PT programs as required programs (strict optional mode), not the old VV RT variants. A successful preflight does not establish pipeline or image correctness.

For external packs, use the standalone native Java shader preflight:

```powershell
cmake -S tools/java_shader_preflight -B build/java-shader-check -DCMAKE_BUILD_TYPE=Release
cmake --build build/java-shader-check --config Release --parallel
ctest --test-dir build/java-shader-check -C Release --output-on-failure
$check = Get-ChildItem build/java-shader-check -Recurse -Filter jshader_check.exe | Select-Object -First 1
& $check.FullName "$env:USERPROFILE\Downloads\Derivative-26.3.zip" -b spirv -d world0
& $check.FullName "$env:USERPROFILE\Downloads\RTXPathTracing_2 (1).zip" -b spirv -d world0
& $check.FullName "$env:USERPROFILE\Downloads\SEUS PTGI HRR Test 2.1.zip" -b spirv -d world0
```

For a subsequent live run, set `JSHADER_GPU_TIMES=1`; collect the shader log and screenshots for each pack, including any error on required passes. Compare the same world, location, time and render distance in the reference renderer. A visual parity claim requires those comparisons.

## Local checks

26/26 CPU/null-backend Conduit CTests; standalone tessellation, geometry and cache CTests; capability fixture (per-pass mip union and legacy names, directory-only link with a zip stub); independent built-in settings and material address tests; 40,000 modeled voxel-traversal comparisons; 10,000 cloud-continuity/transport cases; independent PT include graph and repository portability checks. Native Slang, full game build, Vulkan execution and visual/real performance verification were not available. The named external shader packs are not certified fixed by these checks.
