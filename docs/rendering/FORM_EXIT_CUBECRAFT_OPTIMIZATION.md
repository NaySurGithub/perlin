# Form exit and CubeCraft compatibility/performance follow-up

Based on the preceding CubeCraft/HUD/Performance source archive, the 2026-11-29 client log and the extracted server packs. No server-specific UI overrides are installed.

## Interactive lifecycle

The previous close path held the form screen open until `screen.exit_pop` animations completed or a two-second guard expired. Now `UiBackend::DetachOverlay` transfers the current document and meshes to a separate render-only slot. `CloseOverlay` immediately unregisters the Form screen and releases text input mode; the outgoing visual is excluded from hover, link, click and covering-screen ownership. The existing animation state is allowed to advance without processing form input or sending duplicate responses. Any replacement overlay cancels the outgoing layer. A two-second visual-only deadline remains as a guard for missing/looping animation events; it does not gate input. Server disconnect, pack teardown and backend destruction clear outgoing documents. The screen-manager test exercises the actual slot selection and detachment helper, screen ownership, and expiration; it is not an end-to-end SDL/D3D12 input test.

## Dynamic form evaluation

CubeCraft uses variable-valued control keys such as `$button_control_name` which resolve to `form_button@cubecraft_buttons.blue_button`. The original compiler parsed the inheritance reference before substituting the variable and therefore created an empty panel. Resolve the complete key before splitting name/reference. Also allow view expressions to read the current collection row and treat the zero max-size sentinel in this pack as unbounded. Nonzero maxima and explicit relative zero expressions remain supported. Zero-sentinel semantics are inferred from the authored pack, not verified with native Bedrock.

`tools/ui_visual/cube_fixture/dynamic-skywars.json` is representative test data using a title recorded in the log; the actual server packet payload is unavailable. `exit-validation/dynamic-before.png` and `dynamic-final.png` were rendered from identical data and pack roots using the production JSON UI evaluator and OpenGL harness. The original scene contained no form-button IDs; the new scene contains fb:0 through fb:4 and their labels. The capture still shows overlapping cards for this mixed fixture; native grid sizing/spacing, exact title flags and true MinecraftTen measurements remain to be verified. The fallback test font and vanilla shim are not the native game resources. The harness reports one missing shim control and one unresolved global; it reports no missing textures for this fixture. No claim of pixel-perfect CubeCraft rendering is made.

## Performance

The supplied log reported 224 custom block definitions taking 13,040 ms, 17,534 ms for the background block asset pass, and all five server packs mounted. This measures join preparation, not steady-state GPU performance. Previous resource stack reload changes appear effective (all five packs processed; one missing entity definition remains in the new log).

- Replace speculative decoding of all non-excluded server image files with on-demand decoding, with per-library bounded decoded-source caches (64 MiB per cache). The old bulk scan selected 1,253 candidate images (about 55 MiB decoded) in these five extracted packs; the actual number required at runtime depends on block definitions and texture references. This is a candidate count, not a measured time saving.
- Normalize filesystem path keys, avoid repeated missing-file probes, and keep decoded sources until the final sheet extraction finishes, then release them. Crop directly from the cached source rather than copying an entire RGBA sheet. Preserve precedence, crop rounding, water recoloring and atlas generation. The caches are local to a library/build and misses are cleared with the build; no global decoded server-image state is shared between staging jobs.
- Preserve per-entity layer-vector capacity between pose evaluations. Skip temporary order allocation and sorting when layers are already in stable material order; retain the same stable sort for unsorted cases. Existing distance/animation thresholds and quality settings are unchanged.
- Repair entity CPU profiling counters (previously never accumulated). With PERLIN_PROFILE enabled, build, draw and tracking/culling/other averages are logged. Profiling is disabled by default.

## Tests run

- JSON UI library and dynamic control-key inheritance: pass.
- Layout, binding, max-size sentinel, animation and HUD routing: pass.
- Screen manager and detached render-only slot: pass.
- Block texture read cache: 256 cells, exact pixels, one source decode and one missing-file probe, invalidation pass.
- GPU mesh ownership helper: 10,000 replacements, maximum 31 active, zero after close; shifted 100 batches reused.
- Title timing and DDUI state: pass.
- Three synthetic reference comparisons (320x180, 640x360, 960x540): zero differing RGB pixels, 806,400 total.

No complete client compilation, Windows D3D12 run, or live Bedrock comparison was possible in this Linux environment. The BlockLibrary and EntityRenderer integration changes require a full native build and benchmark. The visual harness uses representative JSON form data, a limited vanilla shim, fallback bitmap font and Mesa software OpenGL. Exact in-game frame rates cannot be inferred from these tests.

## Windows profiling

From the built client directory in PowerShell:

```powershell
$env:PERLIN_PROFILE = "1"
$env:PERLIN_FRAME_STATS = "5"
.\Perlin.exe
```

Join CubeCraft, wait for loading to finish, then play normally with the same settings/pack. Log entries include average, 1% low, hitch stage and entity breakdown. This is opt-in and should be disabled for normal play (remove the environment variables). The supplied log did not contain frame profiling; it cannot identify the dominant steady-state bottleneck. For isolation, compare a second session with the user Java sky pack and mods disabled, changing only one setting at a time. No visual quality settings are changed automatically in this patch.
