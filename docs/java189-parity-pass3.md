# Java 1.8.9 parity and CPU optimization: pass 3

Continues pass 2. Movement behavior was reviewed against the supplied 1.8.9 client JAR (SHA-256 `14f0d96d1a56fb4f5c3b2233d00699525893fe5ce3dcf181e7de59120595d298`). No game binaries are included.

## Parity

- Match the sprint timer and input ordering in EntityPlayerSP (`bew`): item use clears the double-tap window, previous forward input is reduced by sneak/item use, start conditions precede the collision/hunger stop conditions, and held sprint can restart after the 600-tick timer expires.
- Match the integer cell iteration of water/lava sensing in World (`adm`), including water's loaded-area requirement and float-valued contractions. Clear fall distance in water; synthetic border collision boxes do not count as liquid or ladder blocks.
- Apply flight vertical input before the small-velocity cutoff; use the legacy ground friction lookup and coefficient.
- Preserve the previous carpet, entity collision, UI, and inventory corrections.

## CPU work

- Use early-exit collision traversal when testing whether any shape intersects, avoiding a temporary collision vector for support and liquid-exit checks.
- Replace string/property-list appearance-cache keys with compact canonical block-state keys. Only resolve the string appearance on a cache miss. Share neighbor connection rules between legacy collision and appearance code.
- Use a scoped 16-slot raw chunk snapshot reader during column appearance refreshes and neighbor updates. Raw states are immutable copy-on-write snapshots; recreate the reader after raw-state writes. This avoids repeatedly locking the Level mutex and resolving the same chunk for each adjacent block. The reader does not change mapped block appearance or the raw-state ownership model.
- Reuse a nametag row buffer with string views and measure width without allocating a prefixed formatting string. Existing glyph rendering is unchanged.
- A proposed per-tick collision-shape cache was rejected: it cut source queries by about 29%, and matched 4,000 differential movement ticks, but did not improve the measured in-memory or Level-backed workloads. It is not in the delivered implementation.

## Verification

Fresh standalone C++23 builds and tests passed for `java189_parity_selftest` (91,846 assertions, including 49,920 exact compact-vs-original appearance comparisons and 41,650 exact direct-vs-snapshot reads), `java189_world_selftest` (including prior carpet/entity-contact cases), and bitmap-only `font_cache_selftest`.

The three informational raw-read benchmarks (518,400 reads each) measured 5.92/6.00/6.05 ms for direct Level reads and 0.560/0.534/0.563 ms for scoped snapshot reads, with identical checksums. These are isolated, single-machine microbenchmarks, not chunk ingestion or FPS measurements. Timings are not assertions.

Full client compilation, Windows/WebAssembly runtime, live multiplayer, GPU performance, and screenshot comparisons were not verified. The environment lacks external client dependencies and generated protocol headers. The fixtures do not establish complete vanilla parity; this update is not a guarantee of acceptance by any multiplayer server.
