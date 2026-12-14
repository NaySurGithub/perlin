# Bedrock Samples refresh and Java shader fixes

## Runtime asset revision policy

- Existing complete caches with the legacy `.ready4` marker are usable without an upstream hash. A successful pinned snapshot records its exact 40-character Git commit in `repo/.upstream-revision`.
- CI can provide `-DPERLIN_SAMPLES_REVISION=<commit>`. GitHub Actions otherwise attempts a bounded `git ls-remote` against Mojang/bedrock-samples main during configuration. Offline/local builds need no upstream lookup. The running client can compare that hint immediately, then checks upstream HEAD on a separate low-priority worker. The startup thread does not wait for the result.
- A different commit queues a refresh, but the optional download only starts on the main menu with no game session or replay. It uses two download connections and one extractor; joining a game or leaving the menu requests cancellation. In-flight network/file operations can finish before observing cancellation. Downloads and extraction never modify the live repo.
- A verified snapshot is stamped in `.refresh/repo`. The next application launch publishes it using directory renames before asset readers start. This is necessary because the vanilla block palette is initialized once per process. It does not force a restart or unload a live world. Interrupted publication can recover `.previous-repo`; old data is cleaned during a subsequent menu refresh.
- The title, server, world and replay lists expose a non-blocking Samples update status (check, queued, download percentage, extraction percentage, restart to apply, or failure). The log records the cached revision, staging attempt, cancellation, and failure. The blocking first-install screen remains reserved for required assets.
- If GitHub is unavailable or the SHA is missing, the existing cache remains usable. A first installation with no valid cache still requires the normal asset download. The optional updater is disabled for headless, explicit offline, and browser sessions.

## Java shader changes

- Point-sampled opaque/cutout first-person hand textures now use the opaque Java hand G-buffer pass instead of the translucent hand pass. Fractional alpha, custom blending and glint retain their original routing. Alpha is examined at texture upload/update, not per draw.
- Split-sampler helper translation keeps sampler parameter names scoped to their declaring functions, supports struct-returning helpers and retains sampler argument positions across overloads. Struct member names are not rewritten as sampler parameters. Cache format revision 17 invalidates stale transformed programs.
- Allocate requested `depthtex0` mip chains and lazily generate them when read, using the existing per-texture invalidation tracker. Unsupported formats fail explicitly rather than pretending a mip chain exists.

## Validation

The dependency-free refresh integration test uses a mocked upstream and downloader with the actual refresh state machine and ThreadPool. The hand policy, sampler helper, Java geometry and tessellation translator, and shader cache tests are also CPU-side tests. They do not verify native D3D12 execution or full pack visual parity. The existing two block/resource layering violations remain unchanged.

Use `cmake -S tools/java_shader_preflight -B build/java-shader-check -DCMAKE_BUILD_TYPE=Release`, build that project, and run its CTest suite to test the translators with native dependencies available. For quick dependency-free checks add `-DPERLIN_PREFLIGHT_TRANSFORM_ONLY=ON`. Native tessellation translation for D3D12 remains unsupported; use Vulkan on supported GPUs for packs requiring tessellation. SEUS PTGI, Derivative, iterationT and RTXPathTracing still need native render verification; no FPS improvement is claimed without measurement.
