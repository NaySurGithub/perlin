# Experimental Java shader packs on browser WebGPU

The existing Java/Iris shader pack loader is used. Its transformed GLSL 450 is
compiled to SPIR-V and a standalone Naga WebAssembly module translates it to
WGSL at runtime. No external shader-conversion server is required. The normal
renderer remains active while pack shaders are prepared. Native backends keep
their previous shader conversion paths.

## Build and deployment

Use the matching Conduit source and install Rust/Cargo and
`rustup target add wasm32-unknown-unknown` alongside the existing Emscripten
requirements. The WebGPU web build enables `PERLIN_WEB_JAVA_SHADERS` by default.
The standard web workflow builds and tests the compiler and packages
`perlin-shader-translator.wasm` beside `index.wasm`. Deploy both together.
The compiler is optional at runtime: a missing file disables Java packs on
WebGPU, not vanilla rendering. On browser builds without the translator use
`-DPERLIN_WEB_JAVA_SHADERS=OFF`.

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

The web CI runs Rust tests and a Node integration test using glslang-generated
SPIR-V and the actual standalone compiler binary. A real browser/GPU render
and visual/performance comparison with native rendering are still required.
