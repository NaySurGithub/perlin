# Native indexed terrain atlas

The built-in terrain and bundled terrain/shadow programs can use a fixed
shader-indexed array of five array-texture descriptors. Entry zero is a
fallback, entries one through four map to the existing atlas pages. The
sampler and mip, layer, and UV calculations are unchanged. The original
four independent texture bindings remain available for other renderers and
custom shader packs. No global unbounded descriptor heap is implemented.

Build both matching Perlin and Conduit source trees. For a native build,
`PERLIN_BUILD_INDEXED_ATLAS=ON` adds the variants to the shader pack using
Conduit's `--variant` packer option; this is the default. Set it OFF to omit
the indexed programs. Runtime selection is automatic on compatible native
DX12 and Vulkan devices. No environment variable is needed.
Unsupported features, missing variants, incompatible sampler bindings,
custom shader packs, graphics safe mode, and pending or failed indexed pipelines fall back to
the regular pipeline. The optional indexed pipeline is queried without
waiting for its compilation. Startup logs indicate whether indexed
descriptors are available; individual draws may still use the fallback. The bind group is immutable and cached
with its texture handles; atlas replacement invalidates the usual group
cache and retires the old native resources.

With a native test build, run `ctest --test-dir build --output-on-failure
--no-tests=error -R indexed_atlas`. The portable test exercises table snapshots
and parallel range scheduling. Native tests compare the actual framebuffer
from legacy and indexed atlas draws across four material pages, both RGSS
settings, near and minifying views, and atlas replacement. Use
`-DPERLIN_REQUIRE_INDEXED_ATLAS_TEST=ON` on a supported hardware runner to
make an unavailable indexed path a failure rather than a skip. The shader
pack must contain the indexed programs. Compile and test with both Vulkan
and DX12 where available.

Use the same captured scene and graphics settings when comparing actual
FPS. Fixed descriptor indexing may be faster or slower depending on the
GPU, compiler, and material distribution. The test is not an FPS guarantee.
