# Java tessellation: round 2

This revision builds on the four-stage Vulkan Java shader path. It adds a native
SPIR-V route for Conduit devices reporting OpenGL ES 3.2 tessellation support.
The feature gate still checks the device, patch limit, and compiler route.
It does not advertise tessellation on WebGL, WebGPU, Metal, or Direct3D Java
shader translation. Conduit's native D3D12 patch pipelines are separate from
Perlin's GLSL-to-HLSL translation; the pinned SPIRV-Cross HLSL backend does not
provide the needed complete stage translation.

The translator now preserves fixed-size patch arrays, checks array sizes and
stage interface matches, resolves explicit varying locations before names,
rejects duplicate matches, and diagnoses missing, empty, or failed tessellation
stage expansions. The cache version is bumped, and failed expansions cannot
reuse cached graphics programs. The standalone checker reports errors rather
than silently omitting a failed stage. Geometry shaders and non-triangle
Java-pack tessellation remain unsupported.

## Preflight before the full client build

From the Perlin root, run the dependency-free translator/cache tests:

```powershell
cmake -S tools/java_shader_preflight -B build/java-transform-check -DPERLIN_PREFLIGHT_TRANSFORM_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/java-transform-check --config Release --parallel
ctest --test-dir build/java-transform-check -C Release --output-on-failure
```

For native compiler verification, use a different build directory:

```powershell
cmake -S tools/java_shader_preflight -B build/java-shader-check -DCMAKE_BUILD_TYPE=Release
cmake --build build/java-shader-check --config Release --parallel
ctest --test-dir build/java-shader-check -C Release --output-on-failure
$check = Get-ChildItem build/java-shader-check -Recurse -Filter jshader_check.exe | Select-Object -First 1
& $check.FullName "$env:USERPROFILE\Downloads\Derivative-26.4_pre2 (1).zip" -b spirv -d world0
```

The native checker uses the compiler versions pinned by the game build. Local
source directories can be supplied with `FETCHCONTENT_SOURCE_DIR_GLSLANG`,
`FETCHCONTENT_SOURCE_DIR_SPIRV_CROSS`, and `FETCHCONTENT_SOURCE_DIR_MINIZ`.
Use the Vulkan native render/readback test in the companion Conduit revision
as a separate GPU correctness gate. Do not interpret translation success as
native compilation or visual parity.

## Verified here

- Both dependency-free CTest tests passed, including fixed patch arrays,
  explicit renamed locations, mismatches, and cache separation.
- Nine Derivative terrain configurations (three programs, default/snow and
  bushy leaves/parallax settings) compiled and linked with Mesa desktop GLSL
  using a combined-sampler validation variant of the expanded shaders.
- Windows SDK identifier, layering, and portability checks passed.

Native Vulkan compilation, the complete Conduit GLES SPIR-V conversion path,
full game compilation, and live Derivative rendering remain unverified. GLES
also lacks other capabilities required by Derivative; this is not a claim
that the entire pack can run there. No changes to the built-in Vibrant Visuals
or software RTX shaders were made in this revision. No supplied shader-pack
source is distributed with Perlin.
