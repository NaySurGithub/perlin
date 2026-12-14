# D3D12 Java shader and sign alignment follow-up

Base: supplied perlin-main (38).zip. Requires the matching Conduit update. Existing settings and rendering quality are unchanged.

## Changes

* Enable the linked vertex/geometry/fragment translation path for D3D12 using SPIRV-Cross HLSL and Shader Model 5.1 DXBC. Conduit binds GS bytecode and retains it in async PSO jobs. Geometry does not use the two-stage cache format. Vulkan continues to use SPIR-V.
* D3D12 now exposes mip generation for eligible sampled/renderable color formats and non-stencil depth formats when the system shader compiler is available. A full-screen triangle reads one mip and writes the next. The generator keeps its descriptors alive through the GPU frame and restores native state tracking afterward.
* Cache generated mip chains within each frame; invalidate on attachment writes, storage writes, depth copies, feedback copies, clears, and target destruction. Generate only after a native pipeline is ready. Release completed graphics conversion futures. Report failed required passes rather than repeatedly treating them as pending.
* Align standing and hanging sign text with modelgen's combined blockstate and element rotations, including ties-to-even decomposition. Wall sign facing behavior remains unchanged. This aligns the text with the existing baked board; it does not change block orientation or claim exact Bedrock model parity.

## Fast native preflight (Windows)

From Perlin root, in PowerShell with a C++ toolchain, CMake and access to pinned dependencies:

```powershell
cmake -S tools/java_shader_preflight -B build/java-shader-check -DCMAKE_BUILD_TYPE=Release
cmake --build build/java-shader-check --config Release --parallel
ctest --test-dir build/java-shader-check -C Release --output-on-failure
$check = Get-ChildItem build/java-shader-check -Recurse -Filter jshader_check.exe | Select-Object -First 1
& $check.FullName "$env:USERPROFILE\Downloads\SEUS PTGI HRR Test 2.1.zip" -b dxbc -d world0
& $check.FullName "$env:USERPROFILE\Downloads\RTXPathTracing_2.zip" -b dxbc -d world0
```

Use the actual archive names on your PC. `-p shadow_block` can isolate the SEUS pass. `-b spirv` checks the existing Vulkan path. The Windows native geometry regression exercises DXBC compilation as well as SPIR-V. The accompanying Conduit test `d3d12_mip_gpu_test` checks color/depth mip generation through actual GPU readback; see the Conduit document.

## Verification and limits

The dependency-free translator/cache suite (3 tests), sign rotation test (80 cases), mip validity test, and 26 Conduit CPU/null tests passed locally. The native mip readback test was syntax-checked against Conduit's public API, not executed. The Windows SDK, native shader compiler dependencies and GPU execution were unavailable. No FPS gain or pack-level rendering success is measured. Java tessellation on D3D12 is still unavailable (the existing translator does not support the HLSL hull/domain path); other backend capabilities remain separate. Do not remove the unsupported-feature checks. Java packs with unsupported storage, image, tessellation or other requirements cannot be guaranteed to run on every device. No shader-pack code or assets are added.
