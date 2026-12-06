# Experimental Java shader packs on browser WebGPU

The existing Java/Iris shader pack loader is used. Its transformed GLSL 450 is
compiled to SPIR-V and the C++ Tint library linked directly into index.wasm
translates it to WGSL at runtime. No external shader-conversion server is required. The normal
renderer remains active while pack shaders are prepared. Native backends keep
their previous shader conversion paths.

## Build and deployment

Use the matching Conduit source and the existing Emscripten toolchain.
The WebGPU web build enables `PERLIN_WEB_JAVA_SHADERS` by default. CMake
fetches pinned Tint, SPIRV-Headers, SPIRV-Tools and Abseil source dependencies.
No Rust toolchain, separate compiler WASM file or conversion service is needed.
Only Tint's shader-compiler targets are linked, not Dawn's renderer. Use
`-DPERLIN_WEB_JAVA_SHADERS=OFF` for a smaller vanilla-only WebGPU build.
The standard web workflow packages the compiler's third-party licenses.

Use the normal Java shader-pack import and selection UI. For early testing,
start with a simple graphics-only pack and use the browser console for `[jshader]`
and `[webgpu]` diagnostics. Pack translation is cached through the normal
program cache. Unusable programs, exceeded attachment budgets, and browser
validation failures detected during pack rendering cause fallback to the
ordinary renderer rather than selecting WebGL solely because of the pack.

## Scope and limitations

This is an initial graphics-stage implementation, not complete Iris parity.
Vertex/fragment programs, standard color/depth textures, comparison shadows,
and fullscreen passes have a translation path. Compute/setup programs,
geometry stages, SSBOs, integer sampler textures, and storage images are
rejected. Packs can also exceed device binding, target, or shader limits or
use GLSL constructs the translator cannot represent. Some unfilterable color
formats fall back to RGBA16F, which may change precision. Do not interpret
translation success as proof of visual equivalence.

The web CI runs a C++ resource adaptation test and a Node integration test
using glslang-generated SPIR-V and the same C++ compiler library as the game. A real browser/GPU render
and visual/performance comparison with native rendering are still required.

## Browser frame scheduling

VSync enabled uses the browser's refresh callback. Disabling it schedules
engine ticks independently of refresh, with timers for explicit caps,
background windows, and GPU backpressure. Browser composition may still
be limited to the display refresh rate. On Windows close all Chrome instances
or launch a separate browser profile to apply flags:

```bat
start "" chrome.exe --user-data-dir="%TEMP%\perlin-uncapped" --disable-gpu-vsync --disable-frame-rate-limit
```

The browser may still throttle background work and actual display updates.
