# Perlin general experience: graphics, performance and extensibility

Perlin is a general-purpose independent Minecraft-compatible client. These features are not competitive-game presets. The graphics and power choices are optional and do not change multiplayer gameplay rules.

## Available settings

In Video settings, select **Anti-aliasing / Upscaler > TAA (native resolution)** to use temporal accumulation at 100% render resolution. The native temporal path rejects history at depth discontinuities and after camera/projection discontinuities. It is not yet integrated with arbitrary external Java shader graphs or offline video exports. Dynamic Lights Fast/Fancy use up to four/eight selected local lights in compatible materials; external Java shaders define their own lighting and do not automatically consume these uniforms.

**Low Latency** selects one frame in flight at renderer initialization, and suppresses frame generation. Restart after changing it. This is a portable queue-depth control, not NVIDIA Reflex SDK integration; the mode may trade throughput for responsiveness. **Battery Saver** limits rendered FPS to at most 60, suppresses frame generation and reduces certain background/upload budgets. **Adaptive Render Distance** opts into a reversible, hysteresis-based reduction of visual distance in response to sustained slow frames. It does not change the user's saved maximum. These features are intentionally opt-in. Automatic Performance Report logs recent settled-world frame-time statistics locally; it is not remote telemetry. Mod details display observed event timing including host wait, not isolated GPU execution time.

The Java pack changes preserve entity material state, correct mirrored geometry normals and tangent signs, protect auxiliary G-buffers from fallback glint and share adjacent base/glint geometry. Exact third-party pack output must still be checked in game.

The title is `Perlin <version> (<channel>)`. GitHub main and tag builds get their channel from the workflow environment. Local builds default to `dev`; use `-DPERLIN_BUILD_CHANNEL=...` to override it.

## Renderer comparison

Use a dedicated prepared benchmark profile, with assets already installed and no personal accounts. The script makes a separate copy for each run and ranks valid reports by slowest 1% FPS, then p99 frame time and average FPS. It rejects fallback backends and incomplete runs, and never changes the original settings.

```
python tools/renderer_benchmark.py path/to/Perlin --template path/to/bench-profile --output bench-results --renderers d3d12 vulkan gles
```

Use only available backends for the platform, and close unrelated workloads. An already accepted EULA is required (or explicitly pass `--accept-eula`). Actual hardware measurements are necessary before selecting a default backend.

## Mod catalog foundation

`catalog/mods-v1.json` is a static, currently empty index suitable for a dedicated GitHub Pages site. It can be updated via reviewed PRs; plugin files live in creators' GitHub Releases, so a dedicated application server is unnecessary. An entry has the following fields (example only):

```json
{"id":"example.tools","version":"1.0.0","name":"Example Tools","description":"General tools","api_revision":4,"bytes":4096,"sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","url":"https://github.com/example/tools/releases/download/v1.0.0/tools.zip"}
```

Run `python tools/validate_mod_catalog.py catalog/mods-v1.json` before publishing. Entries require versioned HTTPS GitHub release URLs, a SHA-256 digest and a bounded file size. The digest must be verified by the eventual downloader; it is not proof that a plugin is safe. The in-client discovery, installation, approval, compatibility and update UI is not implemented by this change. Review mod permissions before installing any code.

## Moments and server integrations

`MomentBuffer.hpp` supplies a bounded checkpoint/packet ring with eviction by age and bytes. It is a tested capture foundation, not yet connected to the live recorder or save shortcut. A full implementation must generate independently reconstructible checkpoints, measure CPU/memory use on weak hardware, and save clips without blocking gameplay. No continuous video encoding is planned for that mode. It must remain opt-in.

The existing mod channel uses Bedrock script messages with `perlin:<channel>` identifiers. This change bounds the inbound queue by both bytes and count, clears it on disconnect/transfer, and reports failed sends to plugins. The existing content announcement/hello protocol and plugin ABI are unchanged. A portable server SDK, authentication/capabilities negotiation and a Perlin Connect service are separate projects; none is deployed here.
