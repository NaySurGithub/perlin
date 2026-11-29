# Server form entrance validation regression

Base: Perlin-Vulkan-Resize-Singleplayer. No server resource pack definitions were edited or bundled. Perlite changes are unaffected.

## Reproduction

The 2026-11-29 log records repeated `Select Settings to Modify` failures: `no buttons in the scene` and `json ui build failed: form buttons were not produced by the ui files, using the built-in layout`. The previously supplied SwimGG pack matching the mounted version 1.46.19 contains a `Modify` route and a staggered fade chain. Its button slots begin with a 50 ms alpha-zero hold, then fade in. Since transparent subtrees are correctly omitted by the renderer, a first frame legitimately has no `fb:` IDs. The prior validator conflated absence in the rendered scene with absence in the authored layout, permanently setting `engineFailed` for the current form.

## Correction

- Track finite geometry/opacity transitions on their actual layout owner. A finite introduction before an infinite decorative animation is still a finite introduction. Unrelated looping art is not a reason to defer missing-control validation.
- Shared `CheckFormButtons` and `CheckFormText` distinguish missing, pending, and present content. A pending transition is rendered normally; no artificial action boxes are inserted. Genuine missing controls still trigger the fallback when the authored entrance finishes.
- Retain successful validation for the lifetime of a form, so a subsequent scroll, page change, visibility change, or animation cannot cause a validated scene to be replaced by the generic layout. Reset on new forms or resource library reset/reload. Exit animation remains exempt from first-frame validation.
- Label/header/divider-only simple forms no longer require a button action for validation.

## Verification

The standalone C++ `form_entrance_selftest` exercises the actual layout/emission/validation code sequentially at 0, 30, 150, 350 and 800 ms. It additionally tests a genuinely missing form with an unrelated looping flipbook, explicit entrance timeout, finite wait followed by a fade, finite fade followed by a decorative loop, and the retained/reset validation gate. All checks passed with the test-only bitmap font. Registered in CTest; the full CMake target was not built here.

The actual SwimGG pack was rendered with the Xvfb/Mesa harness at zero and 800 ms using 19 representative fixtures (18 distinct titles, with a separate two-choice Settings variant). Nine fixtures, representing eight distinct titles, have no emitted button actions at zero; they now validate as pending. All 19 have emitted button actions at 800 ms. The original first-frame test would reject those nine. The Settings route is pending at both 0 and 30 ms; two button action IDs are present by 150 ms. The capture uses the same shared validator as the production form screen. The current source preserves the authored two-slot Settings layout; it does not create extra controls for the other three choices shown in the fallback screenshot. Real live form payload and native Bedrock screenshots are needed to determine whether those additional choices are intentionally hidden, are a pack/server revision mismatch, or need another compatibility fix. Missing book/bed icons in the captures are vanilla assets unavailable to the test harness, not evidence that Perlin's installed resource lookup fails. The screenshot-derived fixture has approximate formatting and guessed vanilla icon paths. Other route data is representative, not a captured network payload.

Layout and UI library regression tests also passed. Synthetic RGB comparison at GUI scales 1, 2, 3 matched all 806,400 pixels. These are not native Bedrock screenshot comparisons. Full Windows compilation and live server testing were unavailable. Other pre-existing JSON UI / DDUI compatibility gaps, including CubeCraft layout overlap, have not been established as fixed in this pass.

Reproduce the real route sweep with `tools/ui_visual/verify_form_entrance.sh OUTPUT_DIR PACK1 PACK2 PACK3 [VANILLA_PACK]` (roots in descending UI priority). `form-entrance-validation/` contains the recorded timings/states, a few captures, and synthetic comparison reports. No proprietary font or resource-pack file is included.
