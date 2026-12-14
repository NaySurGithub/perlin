# Java shader backend continuation

This revision builds on D3D12_JAVA_SHADER_SIGN_FIXES.md and requires the matching Conduit update. It does not change rendering quality, the FPS preset or the sign transforms.

## Changes

- D3D11 can translate and bind linked Java vertex/geometry/fragment programs through SPIRV-Cross HLSL. The geometry program cache now stores and reloads the complete stage set; cache schema 16 replaces the previous schema. Ordinary two-stage programs and tessellation remain distinct.
- Preserve source-specific mipmapped sampling when merging HLSL texture/sampler bindings. Reject failed required image and storage-buffer allocations instead of silently substituting dummy resources.
- Reinitialize shader storage and history after target resize, invalidate partially recorded shadow work on failure, and respect the device's color-target limit when batching clears.
- Conduit adds D3D11 geometry-stage state and native color mip generation on eligible D3D11/GLES targets. Depth mip generation on these two backends, D3D11 graphics UAVs, GLES geometry shaders and D3D tessellation remain unsupported.

## Before a full client build

Use the standalone preflight in D3D12_JAVA_SHADER_SIGN_FIXES.md. The checker accepts `-b hlsl` for the D3D11 translation path, `-b dxbc` for D3D12, and `-b spirv` for Vulkan. For example, after building the preflight and setting `$check` as in that document:

```powershell
& $check.FullName "$env:USERPROFILE\Downloads\SEUS PTGI HRR Test 2.1.zip" -b hlsl,dxbc,spirv -d world0 -p shadow_block
```

Use your actual archive filename, and repeat without `-p` for all passes. The HLSL output check does not replace native D3D11 shader creation or a game render. The matching Conduit document describes small GPU readback tests that do not build Perlin.

## Verification

27 Conduit CPU/null tests and three standalone Java translator/cache tests passed locally. Pack mip-validity and frame-work tests passed (including randomized draw/transition lists and cache lookups). Native readback test sources passed a C++ syntax check against the public API. The Windows SDK and native shader dependencies were unavailable for GPU execution. Full game builds, exact formatting CI, pack rendering and FPS measurements remain unverified. The existing layer checker reports two issues in both the original and modified trees: a blocks/resources dependency cycle and ServerBlocks.hpp including BlockTransform.hpp. The portability and Windows SDK identifier checks pass. No supplied pack source is incorporated.
