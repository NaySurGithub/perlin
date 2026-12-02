# Live GPU transfers and upload memory

This renderer-only update builds on the previous Perlin and Conduit build-fix archives. It does not change account types, authentication, multiplayer protocols, the Perlin API revision, or Java shader-pack compatibility.

## Default path

- Adjacent compatible buffer copies remain coalesced. Consecutive non-overlapping texture regions with the same source and target share a native copy call (up to 16 regions in a stack batch).
- Vulkan graphics transfers insert explicit transfer-write dependencies between writes to overlapping destinations. Texture overlap planning is bounded and falls back to ordered copies rather than spending unbounded CPU time on a fragmented atlas.
- Graphics staging batches skip large holes in the pending CPU byte array instead of transferring data already handled on another queue.
- CPU staging retains its high-water allocation during sustained streaming and releases it after a quiet interval. Large allocations over 64 MiB are reclaimed sooner. Oversized transient graphics rings that are only lightly used for many frame-slot cycles can also be retired. Pending writes are never discarded by reclamation.

## Automatic dedicated-copy path

Live and fresh transfer scheduling now select compatible hardware and sufficiently large batches automatically. See [automatic multi-queue rendering](rendering/MULTI_QUEUE.md) for the current implementation, supported resource types, bounds, multi-queue dependencies and validation/safe-mode fallbacks. The original tests below describe the earlier implementation; its dedicated-queue path has since expanded to eligible compressed and 3D sampled textures and mixed parallel recording. No environment variable is required.

## Verification

All nine Conduit CPU/null CTests passed (GCC Release, warnings as errors). The actual Perlin `GpuCore.cpp` and `gpu_submission_selftest` linked against that null library passed with GCC and Clang ASan/UBSan. Tests cover byte-for-byte readback on graphics and dedicated-copy paths, fresh and live texture regions, live buffers, overlapping writes, tiny and late upload fallbacks, frame-slot reuse, and reclamation of two idle 2 MiB transfer slots. The sanitizer run instruments the Perlin GPU core and test; the linked Conduit library is the release null build. Native GPU backend builds, real queue synchronization on hardware, complete Perlin builds and actual FPS/RAM measurements remain unverified here. Benchmark against an identical scene, settings and backend to establish actual native performance.
