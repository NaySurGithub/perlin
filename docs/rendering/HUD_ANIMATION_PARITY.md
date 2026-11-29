# HUD text and screen-exit parity follow-up

Base: Perlin-Native-Game-Performance.zip. Uses the latest user-provided extracted SwimGG and CubeCraft packs and the supplied HUD/form screenshots. No server-specific offsets or replacement UI definitions are added to production. This is a targeted engine correction, not proof of complete Bedrock parity.

## Text

SwimGG's kill-feed label specifies a 0.8 font scale. The former bitmap drawer rounded this scale to a device-pixel integer independently of the layout's fractional measurement. At GUI scale 2, the rendered scale became 1.0 instead of 0.8. Additionally, the scene drawer rounded every color/word fragment's width independently and snapped the origin of each fragment before drawing. These behaviors caused text overlap or gaps. Use one fractional advance/scale for measurement and rendering, retain fractional fragment origins, and snap absolute glyph bounds to physical pixels. Keep the original resource-pack private-use glyph dimensions. Exact width is used for layout, while the integer API remains available for older callers. MinecraftTen positions also use the fractional origin; its raster metrics and font discovery remain unchanged.

Fixed-height explicit scene text labels center the measured line block vertically, using font ascent/descent and interline padding rather than padding every line. For JSON UI labels without an explicit alignment, infer horizontal alignment from the label's own anchor. Authored alignment and offsets are preserved. This is a plausible layout interpretation, not a native glyph-by-glyph measurement. SwimGG's feed and status labels use the regular bitmap font, not MinecraftTen. No proprietary font is included.

`tests/ui_fractional_text_selftest.cpp` compares vertex position and atlas coordinates for single-run vs per-character colored text at 4 device scales, 4 font sizes and 3 alignments (48 comparisons). Run `tools/ui_visual/verify_text.sh`. All passed.

## Form exits

The actual SwimGG server form defines a window fade of 0.18s, a pin-offset animation of 0.20s and a hold followed by a 0.05s tail that signals `screen.exit_end`. The previous patch detached input correctly, but retained the outgoing slot for up to two seconds and lost ancestor-propagated opacity at intermediary panels. The corrected runtime retains an inherited descendant alpha separately from a node's own alpha, resolves animation lists through the property path, and computes the remaining finite event-owned chain duration. Decorative loops, inactive/hidden controls and completed records cannot extend the transition. The end event also terminates the transition. The form evaluates the exit event before detaching, and only creates an outgoing slot if a finite active transition exists. No fixed two-second retention remains in that path. It continues to release input immediately, advances the outgoing scene at up to 60Hz and discards it on replacement or expiration. Fully transparent subtrees emit no geometry. The timer's finite chain bound follows authored animation durations; exact native behavior for other screen events and arbitrary looping chains is not established.

`tools/ui_visual/verify_hud_parity.sh OUTPUT HIGH_PACK NEXT_PACK LOW_PACK [VANILLA_PACK]` uses the same production layout/emitter and software OpenGL capture, representative data, the actual SwimGG long form and actual authored animation references in a limited test-only root wrapper. The native base screen and complete vanilla texture/font resources are not available in this environment. The following results are from that wrapper, not a native Bedrock trace:

| elapsed | remaining lifecycle | batches | vertices |
|---:|---:|---:|---:|
| 0 ms | 230 ms | 16 | 672 |
| 90 ms | 140 ms | 16 | 672 |
| 179 ms | 51 ms | 16 | 672 |
| 181 ms | 49 ms | 0 | 0 |
| 250 ms | 0 ms | 0 | 0 |

The captured pixels at 181 ms and 250 ms are entirely the neutral background. HUD fixtures at GUI scales 1, 2, 3 and 4 report no missing controls, unresolved variables or missing textures. The kill-feed samples have distinct colored words and the pack's private-use crown glyph. The fallback bitmap font is not the original game font (e.g. the middle-dot character renders as a question mark); two vanilla chevron textures are missing in the form capture. The supplied screenshots differ in content, resolution and background, so the HUD output is not compared numerically to them.

## Regression and limitations

- JSON UI layout, bindings, animations, invisible-control transitions, 180 ms + 50 ms lifecycle: passed.
- 48 fractional text geometry comparisons: passed.
- Screen ownership and detached slot, label layout, title timing, DDUI store, mesh lifetime (10,000 replacements), texture cache: passed.
- Exact synthetic pixel comparisons: 0 differences across 806,400 pixels at 1x, 2x, 3x.
- Re-ran representative CubeCraft game selector and dynamic SkyWars form. The latter still produces overlapping controls, and the selector fixture lacks a vanilla texture. The mixed payload is representative, not a captured native form packet. Do not infer full CubeCraft parity from these tests.

Full native client compilation and Windows D3D12/live server verification were not possible here. The Xvfb test uses Mesa llvmpipe and a fallback bitmap font. No new game FPS claim, no new complete client reverse-engineering claim, and no claim of exact Bedrock parity for arbitrary packs. Previous performance and DDUI changes are retained.
