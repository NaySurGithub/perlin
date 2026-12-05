# Mod API revision 4 and graphics performance

Build this client against the accompanying revision-4 Perlin API checkout. For example, from a Developer PowerShell with the two repositories extracted as siblings:

```powershell
cmake --preset windows-clang-cl-fast -DPERLIN_API_SOURCE_DIR=../perlin-api-main
cmake --build build/windows-clang-cl-fast
```

Use an absolute API path if your source layout differs. This bundle does not change the Conduit or Perlite repositories. Existing dependencies still need to be available. For plugin usage, consult the API repository's `docs/RETAINED_GRAPHICS.md`.

## Rendering implementation

Previously, every changed plugin layer allocated a separate mesh for each draw command. The new code decodes geometry into one indexed mesh per layer and emits indexed ranges. Consecutive ranges with the same texture and clip can be combined without reordering alpha-blended draws. Retained meshes can update changed contiguous spans of their GPU buffers when vertex and index counts are unchanged. Layers whose geometry is unchanged do not reupload it, even when their transform, visibility or order changes. Streaming layers opt into the existing frame mesh ring. Host-side duplicate submissions avoid copying and decoding geometry again.

For a single layer containing 100 commands, this changes the mesh count from 100 to one, independent of the number of textures. Actual draw counts depend on texture and clip transitions; 100 compatible adjacent ranges can become one, while 100 different ranges remain separate draws. This is a structural example, not a measured GPU benchmark. Use the existing GPU/CPU frame timing tools to measure actual results for a particular mod and backend. The new usage operation exposes per-plugin retained data and submission counters, not frame-time measurements.

## Validation

* All nine API CMake/CTest checks passed with revision 4.
* `mod_rev4_host_test` exercises the real batch dispatcher and graphics operation handlers, including indexed geometry conversion/coalescing, transforms, partial updates, invalid input, permission enforcement and mutation reply-capacity preflight. The test uses a minimal WASM lifetime and reply shim, and does not require a GPU. The intentionally malformed batch causes one expected schema diagnostic when `PERLIN_MOD_WIRE_CHECK=1`.
* API coverage and backward-compatibility checks passed against the client and the supplied Perlite source.
* The complete native client build could not be configured in this environment because the external `mcbe_shaders` download was unavailable. No native executable, end-to-end GPU test, FPS improvement, or resource-pack filesystem integration run is certified by the tests above. Renderer integration and platform builds remain to be verified.

## Plugin color compatibility and command caching

The host interprets packed UI colors as `0xRRGGBBAA`, including straight alpha.
The scene emitter now produces `#RRGGBBAA`; the shared parser also accepts the
previous host's `rgba(r,g,b,a)` spelling with integer byte channels. Native
rectangles, gradients, borders, lines, formatted text and image tints no longer
require plugins to rasterize their colors into textures.

Persistent GPU layers cache their validated command stream and its decoded
commands until their bytes change. Submitting identical bytes retains the cache
and only updates layer metadata. Uniform uploads can reuse a frame-local ring
slice within a layer when the bytes and layout size have not changed. Retained
UI geometry vertex patches validate only the changed vertex records; identical
texture updates are skipped, and same-size texture uploads preserve the GPU
resource when supported by the backend. These are host-side optimizations with
no wire format or ABI change. Actual speedups are workload- and backend-dependent.
