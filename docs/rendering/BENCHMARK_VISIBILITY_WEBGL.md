# Benchmark, visibility and WebGL follow-up

This source tree retains the earlier Maximum FPS / Memory optimizations.

## New benchmark implementation
- A Go standalone runner (`tools/standalone_benchmark`) launches existing binaries
  with isolated data, fixed workload, repeated/interleaved comparisons, process
  memory/CPU sampling, and HTML, JSON and CSV results. It checks backend fallback,
  generated frames, VSync, FPS cap, render scale, seed, duration and effective
  distance (v2 only). See the runner README for all limitations.
- Engine benchmark phase boundaries now exclude the warmup-crossing interval;
  telemetry records raw frame intervals, focus, size, effective/granted radius,
  scale and shader readiness. Frame-presentation tracking no longer allocates a
  temporary vector every frame or remains enabled indefinitely after a run.
- Existing legacy 1% low definition is preserved for historical comparisons;
  v2 adds total time over the slowest 1% and 0.1% of frames as separate metrics.

## Additional CPU optimizations
- Section-connectivity fast paths for full-air, full-solid and boundary-isolated
  layouts, with reference-comparison tests; general flood fill remains for
  complex components. Chunk hash mixes coordinate bits before bucket indexing.
- Reuse completion queues, dirty-list and eviction scratch storage on idle and
  active frames rather than allocate disposable containers.
- Conduit skips scans of pending retire batches when fence values have not
  advanced, while still visiting new retirement requests.

## Browser/WebGL 2
The user's errors are caused by WebGL's permanent index-versus-other-data buffer
classification. A first bind to COPY_WRITE_BUFFER classifies a new buffer as
other data. Binding it later to ELEMENT_ARRAY_BUFFER is invalid. Perlin also
previously combined vertices, indices and uniforms in one transient buffer.

The GLES Emscripten path now creates dedicated index buffers with an initial
ELEMENT_ARRAY_BUFFER bind; Perlin has separate index and ordinary frame-ring
chunks for WebGL, with separate allocation cursors, and no uniform group for
index-only chunks. Native APIs retain the combined ring. All identified UI and
skin index allocations use IndexRing. The terrain pattern is index-only for
WebGL, which does not support its GPU storage/compute path. CPU staging uploads
still use bufferSubData into the correct destination type. Conduit rejects mixed
index+vertex/uniform/storage/indirect usage in the WebGL path and skips invalid
indexed draws. Cross-class GPU copies use explicit bounded readback and upload
rather than prohibited copyBufferSubData; this may stall and is not the normal
mesh-upload path. Browser-only inline flush avoids an unnecessary CPU snapshot.

The WebGL2 rule is documented at https://registry.khronos.org/webgl/specs/latest/2.0/
under Buffer Object Binding and Copying Buffers. Rebuild BOTH repositories into
the web bundle; changing just loader JavaScript cannot fix the compiled renderer.
Perlin must be built with the local updated Conduit checkout
(`-DPERLIN_CONDUIT_DIR=../conduit-main`). Deploy index.js/index.wasm and matching
worker/static assets together. Clear stale web service-worker/cache files if
needed; avoid deleting IndexedDB game worlds unless backed up.

The missing optional perlin-config.json / relay ping on static hosting are
separate from the rendering failure; Microsoft login requires a configured relay.
The Chromium powerPreference warning is a browser limitation, not a draw error.
Missing popup controls, Unicode font extraction and audio assets are separate
issues and are not fixed by this buffer change.

## Verification limits
Focused standalone C++ tests and Conduit CPU/null tests pass; browser regression
HTML is supplied in Conduit but both headless Chromium attempts failed to get a
usable GPU context / complete the test here. No Emscripten toolchain or complete
Perlin dependency tree was available; full native and WebAssembly builds and
real-device FPS are unverified. The WebGL integration and EM_JS readback path
need a real web build test. CPU microbenchmarks are not FPS improvements.
