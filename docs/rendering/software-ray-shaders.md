# Java shader compatibility and experimental software ray tracing

## Build and selection

Use the updated Conduit shader packer before building Perlin. `PERLIN_BUILD_SOFTWARE_RT` defaults to `ON`; set it to `OFF` if experimental shader compilation is not desired. In the shader selection UI, select `Path-Tracing (RTX) [Experimental]`. Its default low setting traces up to 12 blocks, medium up to 24, and high up to 32 with an additional approximate diffuse bounce. Unsupported optional shader variants fall back to the normal Vibrant Visuals renderer. The log records that fallback.

## Third-party shader packs

Install your own original shader ZIPs through the usual shader-pack workflow. No source, textures or license text from the three reference packs are incorporated into these repositories.

The loader now retains supported required feature flags, discovers lettered compute-only passes, reads option values from shader properties, validates option overrides, and honors persistent color attachments and property-defined target formats. The main fullscreen sources of Vibrant Java and RTXPathTracing_2 expanded without include errors in directory-loader tests. That is not a native shader compilation or rendering test. Derivative requires TESSELLATION_SHADERS; this feature is still unsupported by Conduit's graphics pipeline. Its remaining passes have not been validated on hardware. Arbitrary Iris/OptiFine shader compatibility is not complete.

## Original Vibrant Visuals changes

The built-in shader adds optional pixel-aligned shadow sampling, approximate atmospheric light shafts and indirect sky lighting. These build on the existing water, atmospheric, foliage and shadow implementation. Performance-oriented settings can disable the additional effects. The Java pack was inspected as a reference, not used as implementation source. Exact visual matching has not been established.

## Experimental tracing implementation

The shader traverses a camera-local 64 x 64 x 64 block occupancy volume using ordinary fragment shader texture reads and grid traversal. The volume uses a 512 x 512 RGBA8 texture (1 MiB) and a compact material lookup. No hardware ray-tracing extensions or compute shader support are required by the tracing algorithm. The volume follows the camera and refreshes after world/material changes; edits are coalesced at up to 250 ms intervals.

The tracer provides hard visibility shadows from fully opaque blocks and world-space water reflection rays, including blocks outside the viewport. Reflected material shading is approximate. At high quality a limited diffuse bounce is sampled. Raster shadows remain relevant for entities and unsupported or distant geometry. Unknown, partial, out-of-volume or otherwise unsupported reflection intersections fall back to the existing reflection/sky path. The tracing path is limited to sky-enabled worlds and supported coordinate ranges.

This is a bounded hybrid voxel ray tracer, not a full progressive path tracer or a complete RTX implementation. It does not trace arbitrary meshes, entities, transparent or partial blocks, every material or infinite-distance rays. It does not provide universally exact hard shadows. The optional backend variants need native compiler and device testing; no hardware compatibility or speed guarantee is made. Software tracing can be expensive even at low quality.

## Validation performed

- C++ Java shader capability tests using real directory-loader sources and a stub for the unavailable ZIP dependency.
- Main fullscreen pass source expansion for the supplied Vibrant Java and RTXPathTracing_2 directories; required tessellation reported for Derivative.
- C++ volume indexing and material encoding tests (262,144 grid indexes, 131,072 material combinations), and built-in settings metadata checks.
- Python traversal-model tests (20,000 randomized comparisons and boundary cases).
- C++ syntax check for the volume snapshot with real chunk and block types and a mock renderer.
- Six Java-to-Slang translation tests and source portability, layering and Windows identifier checks.
- Conduit optional shader variant packer tests (seven cases).

A complete Perlin build, native Slang/GLSL compilation, GPU output, visual parity, and performance measurement were not possible in this environment. These remain necessary before enabling this experimental mode for production use.
