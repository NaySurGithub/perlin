# Java shader compatibility and experimental software ray tracing

## Build and selection

Build with the Conduit shader packer and `PERLIN_BUILD_SOFTWARE_RT=ON` (the default). Rebuild the shader pack and client together. Choose **Path-Tracing (RTX) [Experimental]** in the shader menu. F3 reports `RTX software: world rays ready` and the active quality tier. Missing required shader programs select the vanilla fallback.

**Balanced** starts at the lowest tier and uses GPU timings when available. **Performance** locks the lowest tier. **Visuals** locks the highest tier. The presets also adjust shadow distance, shadow resolution and bloom. The presets leave world reflections available.

| Path Quality | Secondary bounces | Maximum ray distance | Diffuse paths per nearby pixel without temporal reconstruction |
| --- | ---: | ---: | ---: |
| Low (Q0) | 1 | 16 blocks, 7 for diffuse | 1 |
| Medium (Q1) | 2 | 32 blocks | 2 |
| High (Q2) | 3 | 48 blocks | 4 |

Adaptive mode ignores repeated frames and consumes each completed GPU sample once. Sustained overload can lower the tier after six slow samples. An upgrade needs a 45-sample window with headroom. After a downgrade, upgrades wait at least 135 samples. Manual quality stays fixed.

## Third-party shader packs

Install your own original shader ZIPs through the usual shader-pack workflow. No source, textures or license text from the three reference packs are incorporated into these repositories.

The loader now retains supported required feature flags, discovers lettered compute-only passes, reads option values from shader properties, validates option overrides, and honors persistent color attachments and property-defined target formats. The main fullscreen sources of Vibrant Java and RTXPathTracing_2 expanded without include errors in directory-loader tests. That is not a native shader compilation or rendering test. Derivative requires TESSELLATION_SHADERS; this feature is still unsupported by Conduit's graphics pipeline. Its remaining passes have not been validated on hardware. Arbitrary Iris/OptiFine shader compatibility is not complete.

## Original Vibrant Visuals changes

The built-in shader adds optional pixel-aligned shadow sampling, approximate atmospheric light shafts and indirect sky lighting. These build on the existing water, atmospheric, foliage and shadow implementation. Performance-oriented settings can disable the additional effects. The Java pack was inspected as a reference, not used as implementation source. Exact visual matching has not been established.

## Native lighting and materials

The renderer rasterizes the visible surfaces. In sky-enabled worlds, it traces secondary rays in a 64 × 64 × 64 volume around the camera. Terrain intersections include opaque cubes, alpha-tested foliage, supported slabs and half-block stair shapes. Missing chunks and unsupported shapes end the local query. Raster shadow maps supply distant and moving shadows and transmit light through stained glass. Entities do not have ray-intersection geometry.

- **Cave Visibility** adds a dim blue-grey light to otherwise unlit surfaces. Set it to zero for complete darkness. Unlit diffuse surfaces skip stochastic sky samples. Authored emission and direct block lighting are evaluated separately.
- **Atmospheric Scattering** controls distance haze. Medium and High also integrate shadowed light along the view ray near the sun.
- **World Reflections** enables local world-space reflections. Water can continue the search on screen beyond the volume. Refraction uses the local terrain and the opaque scene. Water depth affects absorption. Medium and High estimate caustics from the wave slopes and approximate thin-glass refraction from screen color and depth.
- **Traced Indirect Light** blends the sampled diffuse path with a lower-noise sky estimate. Native resolution uses a stable spatial sequence. With temporal upscaling active, the path sequence rotates and the existing resolver accumulates history.

For whole block tiles, the loader reads a sibling `*.texture_set.json` in the same resource-pack layer. The optional material atlas stores 16 × 16 samples per map. It accepts metalness/emissive/roughness (MER) and tangent-space normal images or RGB byte arrays. A height image supplies slopes when a normal map is absent. Image names are relative to the texture-set directory. PNG and TGA references are supported. Animated maps use the first square frame. Cropped tiles and ordinary assets retain their material hints. A local light grid selects one candidate per 4 × 4 × 4 region from emissive full cubes. Secondary hits use material color, MER and geometric normals.

The implementation uses software voxel traversal. It has no DXR acceleration structures, per-triangle entity tracing, dedicated ray denoiser or vendor upscaling integration. Reflections outside the volume depend on screen data or sky lighting. Glass and water are transmissive during opaque visibility queries.

## Frame pacing and uploads

The 512 × 904 RGBA8 volume contains 512 geometry rows, 384 material rows and 8 light rows. Moving the origin by one section on one axis reuses 48 of 64 sections if their columns are unchanged. Nearby edits are coalesced for 125 ms. A change confined to one 16-block vertical band with unchanged materials and lights uploads 256 KiB instead of the full 1,851,392 bytes. New or out-of-sequence textures receive a full upload.

The renderer can skip a busy world snapshot and use its previous valid one. Mesh notifications can wait up to two frames before the renderer blocks to drain the queue. The upload scheduler measures recent costs by mesh size. It admits the first valid mesh to prevent starvation and checks later uploads against both the world and upload deadlines.

## Checking a change

The renderer tests cover material decoding, atlas addressing, volume moves, traversal, light selection, adaptive quality, mesh pacing, partial uploads, dark surfaces, emissive tiles and removing packs. The Vulkan prepass tests compare single-pass, equal-or-nearer and strict-equal output pixel by pixel. Tests with unavailable graphics backends can skip. Check that the GPU log actually reports the RTX software pipeline.

```sh
ctest --test-dir build -R 'ray_materials|software_ray|streaming_pacer|builtin_shader_settings|level_undo|prepass_gpu|gpu_level_unload'
```

For repeatable renderer measurements, build `render_bench` and use the matching shader pack. The examples use radius 8, 1,200 measured frames, one mesh refresh per frame, Direct3D 12, Q0 and 1920 × 1051. Substitute `vulkan` for Vulkan. Omitting the final `cave` selects the waterfront.

```sh
render_bench perlin_shaders.pack 8 1200 1 dx12 0 1920 1051 cave
render_bench perlin_shaders.pack 8 1200 1 dx12 0 1920 1051
```

The PT benchmark uses a fixed voxel snapshot and an orbiting camera. It discards 60 warmup frames and reports offscreen submission time including mesh refreshes. The 1% low is 1000 divided by the mean duration in milliseconds of the slowest 1% of submissions. There is no presentation, simulation, network traffic or live world streaming. Compare multiple runs at identical settings. For player-visible results, repeat the route in the client with the same render distance, packs, frame cap, upscaling and frame generation settings. Check the `[perf]` entries in the client log.
