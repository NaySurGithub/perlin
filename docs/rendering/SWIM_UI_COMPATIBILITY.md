# SwimGG JSON UI compatibility and performance pass

Based on the preceding Visual Parity archive, the user's extracted server resource packs and the diagnostic log. No server assets, live account identifiers or original log are included in this source release.

## Evidence

The log records live UI mesh counts of 2,048, 4,096, 8,192, 16,384 and 32,768 while forms were opened. The server form definition is about 3 MB. A large number of lazy screen factories have `max_children_size: 1` and four IDs mapped to equivalent wrappers. Their descendants use explicit `collection_index` values and scoped view bindings. The old evaluator ignored the cap and sometimes inherited the outer row index instead of the explicit descendant index. The pack also uses `aseprite_flip_book` for logos, FFA preview artwork, region dots and hub tiles. The old animation runner had no Aseprite support, and regular flipbooks without a duration could finish immediately.

## Changes

- Enforce factory caps; apply explicit collection indices, preserve named scopes and resolve sibling source controls without retaining dangling pointers. Keep empty form placeholders as empty strings. Resolve array bindings and native bound image properties.
- Reuse unchanged measure inputs within each layout evaluation. Cache identical compiled factory references within a factory/variable scope (aliases with different names are still compiled independently).
- Parse Aseprite array-export metadata and sample variable-duration frame coordinates; calculate normal flipbook duration from frame count and FPS when omitted. Respect looping and non-looping playback. Thread metadata through forms, HUD and other JSON UI screens. Preserve static animated arrays during deferred binding resolution.
- Honor bilinear image filtering and grayscale via separately cached texture variants. Cache missing image dimensions per resource-pack generation, and use the same pack precedence for images and sidecars as UI definitions.
- Keep only the active GPU scene per slot; transfer identical geometry meshes, destroy obsolete geometry, release closed overlays, use transient meshes for mod tint rendering. CPU geometry is retained for equality checks; this is a memory/CPU tradeoff to reduce GPU uploads.
- Do not block the game thread waiting on form compilation; show built-in fallback while warming. Distinguish pending/failed URL images and avoid copying downloaded bytes for every binding read. Only write continuous form scene dumps when explicitly requested. Adaptive form animation cadence targets 30 Hz on inexpensive layouts and backs off on costly evaluations.

## Reproducible validation

`tools/ui_visual/verify_swim.sh OUTPUT_DIR PACK1 PACK2 PACK3 [VANILLA_PACK]` loads the actual supplied pack files from disk. Use the highest priority pack first. The included fixture data uses titles from the log and representative text/texture paths, not replayed server form packets. The test-only common-control shim is used only if no vanilla resource pack is supplied. Original vanilla icons, MinecraftTen font and some common controls were unavailable in this container. Exit code 3 records missing dependencies; it does not mean full-screen parity passed. The captures were rendered with the production JSON UI evaluator, emitter and Canvas via Xvfb/Mesa software OpenGL, not the full Conduit/D3D12 client. The report logs are in `swim-validation/`.

Same representative data and stub, prior evaluator versus updated evaluator (without animation time):

| Screen | Evaluated nodes before | After | Draw batches before | After |
|---|---:|---:|---:|---:|
| Select Game | 7107 | 201 | 1087 | 31 |
| Select FFA Arena | 2476 | 308 | 417 | 49 |

The FFA fixture lacks nine vanilla item icons because the vanilla pack was not available. The hover capture rendered the actual composite FFA preview art from the supplied pack with its sampled Aseprite UVs. The Select Game and Regions fixtures had no missing textures; Duels Queue lacked two vanilla chevrons. All four had three missing inherited controls during tree compilation. Cold timings vary considerably due to image loading, so no FPS improvement is claimed. The synthetic 1x, 2x, 3x visual regressions matched all 806,400 pixels exactly. The mesh ownership selftest used synthetic batches, not a real GPU, and retained 31 handles across 10,000 scene replacements, released all on close, and made 10,030 allocations instead of 310,000 when one mesh changed per update. Layout, library and DDUI data-store unit tests passed. The final integration-only edits were not built into a Windows executable.

## Remaining gaps

A full client build was blocked by unavailable external dependencies (including GLM and the renderer stack), and the Windows Bedrock executable cannot be run in this Linux container. The server log does not contain complete original form packet JSON. Native Bedrock visual parity, all JSON UI binding conditions (including forward-source and cross-scope dependencies), complete focus/controller and native custom renderer behavior, animation events and exact timing, actual D3D12 GPU lifetime/FPS, and full DDUI/Ore UI are not verified or complete. Aseprite support targets the standard untrimmed, unrotated array export used by these packs. Compare against actual in-game screenshots and frame profiling on Windows before claiming parity.
