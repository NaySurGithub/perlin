# Native Java shader-pack tessellation

The Java pack renderer can now translate the vertex, tessellation control,
tessellation evaluation and fragment stages into one native Vulkan graphics
pipeline. It advertises `TESSELLATION_SHADERS` only when Conduit reports native
support and at least three input patch vertices, and the renderer is using the
native SPIR-V compiler route. Direct3D 12 has native Conduit patch-pipeline support
from the preceding release, but the Java pack translator does not yet emit
HLSL hull and domain stages. Other Java pack backends do not advertise this feature.

## Implemented scope

- Three-control-point triangle patches match the existing indexed terrain mesh.
- Neighboring stage interfaces share locations, including matrix attributes,
  per-control-point arrays and patch-qualified values. Shared uniform and sampler
  allocation includes all four stages. The final evaluation stage performs the
  clip-space conversion; it is not applied twice.
- All four native Vulkan stages are parsed and linked together by glslang before
  generating SPIR-V. Cache entries contain both tessellation binaries, stage source
  hashes and the input patch size; incomplete or old cache entries are rejected.
- Vulkan resource transitions and UAV barriers include supported tessellation
  stages; unsupported stage bits are excluded. Legacy depth-only fragment
  substitution is bypassed on tessellated terrain. Failed native modules or
  graphics pipelines report an error instead of silently using triangle rendering.
- Quad/isoline domains, non-three-control-point patch programs, geometry combined
  with tessellation, and legacy implicit varyings across tessellation stages are
  explicitly unsupported. This does not imply complete Iris compatibility.

## Before a full build

From the Perlin root, configure a standalone compiler checker; it does not
build the game, renderer, or server:

```powershell
cmake -S tools/java_shader_preflight -B build/java-shader-check -DCMAKE_BUILD_TYPE=Release
cmake --build build/java-shader-check --config Release --parallel
ctest --test-dir build/java-shader-check -C Release --output-on-failure
$check = Get-ChildItem build/java-shader-check -Recurse -Filter jshader_check.exe | Select-Object -First 1
$pack = "$env:USERPROFILE\Downloads\Derivative-26.4_pre2 (1).zip"
& $check.FullName $pack -b spirv -d world0 -p gbuffers_terrain
& $check.FullName $pack -b spirv -d world0 -p gbuffers_terrain_solid
& $check.FullName $pack -b spirv -d world0 -p gbuffers_terrain_cutout
& $check.FullName $pack -b spirv -d world0 -p gbuffers_terrain -o SNOW_PHYSICS=true -o BUSHY_LEAVES=true
& $check.FullName $pack -b spirv
```

The compiler dependencies use the same revisions as the main project. An
existing local checkout can be supplied through `FETCHCONTENT_SOURCE_DIR_GLSLANG`,
`FETCHCONTENT_SOURCE_DIR_SPIRV_CROSS`, and `FETCHCONTENT_SOURCE_DIR_MINIZ`.
Set `PERLIN_PREFLIGHT_TRANSFORM_ONLY=ON` to build only the dependency-free tests.
The checker is a shader-source/SPIR-V preflight, not a Vulkan draw test.

## Validation for this revision

The dependency-free preflight builds and passes its translator and cache tests.
Three supplied Derivative terrain programs in three configurations (default,
snow + bushy leaves, parallax) were expanded with a separate include/GCC
preprocessor harness and transformed through the production C++ translator.
All nine were compiled and linked by Mesa OpenGL 4.5 llvmpipe in a combined-
sampler validation configuration (Vulkan descriptor-set annotations removed).
This verifies GLSL tessellation linkage, not Vulkan SPIR-V or rasterized output.
The native compiler build was blocked by GitHub DNS failure; the Vulkan device
path, entire Derivative pack and actual graphics output remain unverified.
Conduit passed 25 CPU/null-backend tests. Perlin layering, portability and
Windows identifier checks passed. No external shader-pack code, assets or
licenses are bundled by this change; the built-in visual rewrite is preserved.
