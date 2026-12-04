# Native frame generation status

Perlin's current portable frame generator remains enabled according to its
existing safety and performance settings. Native NVIDIA DLSS-G is **not** enabled
by this source revision: the renderer has camera-compensated temporal estimates,
not frame-matched dense motion for all dynamic and skinned geometry. The Conduit
vendor integration delivered alongside this source provides the API needed for
that work, but it must not be fed a camera-only field disguised as dense motion.

For developing against the accompanying Conduit source, configure Perlin with
`-DPERLIN_CONDUIT_DIR=/path/to/conduit-main`. This avoids fetching an unrelated
Conduit revision. Once Conduit is published, pin the appropriate upstream commit
using `PERLIN_CONDUIT_TAG`. No proprietary NVIDIA DLLs are bundled.

Remaining native renderer work: produce signed floating point RG motion for
terrain and dynamic meshes including previous bone/vertex transforms; handle
transparent materials, animation and invalid regions; capture a separate UI
alpha layer and correct pre-UI image; synchronize real frame tokens and Reflex
markers with actual input/simulation/submission; switch the D3D12 swapchain to
vendor pacing with safe recreation and a portable fallback; validate with the
NVIDIA SDK on RTX hardware. Java/RenderDragon shader packs also need compatible
motion and depth buffers before native or portable frame generation can safely
run with arbitrary pack shaders.

This revision reduces Java pack CPU submission overhead with bounded exact-key
texture descriptor reuse, fixed-size descriptor arrays, reusable draw scratch
vectors, default texture transition deduplication and frame-local exact-byte
uniform-ring reuse. Shader pass order, material settings and output resolution
are not changed. Benchmark on real packs before asserting FPS improvements.

Portable update: the motion search runs in a reusable low-resolution field instead of for
every full-resolution pixel. Integrated GPUs use a coarser tile size, and full-resolution
reconstruction validates motion before using it. This is not a substitute for dense per-object
motion. Java shader submissions now also reuse hot pipeline lookups, skip empty draw groups,
use conservative clip-plane AABB tests, and reuse per-pass grouping scratch. No measured
GPU speedup or DLSS quality equivalence is claimed.
