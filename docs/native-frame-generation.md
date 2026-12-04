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
NVIDIA SDK on RTX hardware. Native frame generation still requires compatible pack motion buffers.
Portable generation now supports a guarded Java pack path when scene capture
and engine depth export succeed; arbitrary pack output cannot be guaranteed.
RenderDragon packs remain excluded.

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

Pacing correction: 2x/3x/4x are adaptive presentation targets. With VSync off,
refresh rate no longer artificially disables them. Max Real Framerate limits
real rendering when generation is enabled; generated presents can exceed that
limit. VSync still limits physical presentation. The scheduler can submit all
budgeted frames in unlimited mode, retry a busy GPU slot within an existing
capped idle window, and periodically retry after an expensive GPU sample.
Beyond the real-frame idle window the predicted extra work budget is limited
to 35% of real work (up to 60% at very short real-frame intervals) and
at most 5 ms; actual work may differ. There are no new
uncapped pacing sleeps. The `[framegen]` log reports requested/planned multiplier,
real and generated presentation rates, capture eligibility and cumulative busy
slot/refused present counts. Presentation submissions are not proof of distinct
physical display scanouts. Actual FPS, latency and quality require GPU testing.

High-FPS update: temporal history is captured even when a pacing cycle has no
generated presents, and the final composited copy is only recorded for cycles
that request synthesis. Short real-frame intervals use a smaller residual
search radius and fewer coarse candidates. Ordinary motion blur is no longer
turned off by frame generation. Java runtime packs keep their own motion-blur
and composite effects; the built-in blur is not applied a second time. Java
pack frames need valid consecutive color/depth history, with stricter color
matching and no disocclusion fill from an unmatched history frame. This is a
conservative compatibility path, not motion-vector parity for every pack.
Additional submission reductions include frame-local uniform-cache lifetime
checks instead of clearing the cache each frame, reusable clear and overlay
scratch allocations, and elimination of identical texture/storage bindings
within an entity pass. No measured FPS multiplier is guaranteed: at 400 base
FPS the real frame costs 2.5 ms, and synthesis costs GPU/CPU time too.
