# Translucent streaming and GPU filter work

Automatic continuation of the shared-section/packed-position renderer. No changes to Conduit or the plugin ABI.

- Translucent sorting keeps the original distance ordering and tie-break rule, but only moves the changed permutation interval. Changed quad intervals are clipped to their individual GPU layer, coalesced across small gaps, and bounded to eight regions per layer. Extension streams (Java shader attributes) are moved in lockstep. The existing upload budget accounts for actual bytes. A completed scan is reused at the exact same camera position and mesh epoch; if the budget leaves a backlog, subsequent stationary frames still process it. Initial uploads pack translucent vertices once into the sort cache and copy those bytes into staging.
- Cave traversal is keyed by connectivity/topology rather than every mesh version change. Replacements with identical section connectivity and base section retain their previous visibility. Real additions, removals, connectivity changes and failed replacement allocations invalidate the traversal.
- The compact depth pyramid stores conservative nonnegative float upper halves. The occlusion loop checks both halves of a word at once only when both samples belong to the rectangle. Taking the minimum encoded half preserves the strict reversed-Z comparison. Unpaired/odd edge samples use their individual half. Full-precision pyramid remains unchanged apart from hoisting row offsets.
- Fractional bloom upsampling combines the same separable tent weights into four bilinear taps, including odd-sized targets when the original sample spacing is at most a source texel on each axis. Exact 2x paths retain their previous cheaper precomputed weights. Incompatible sizes keep nine taps. This is equivalent in real arithmetic, not a bit-identical native sampler guarantee. Additional per-pixel arithmetic can offset savings on some hardware.
- Atlas layer and foliage kind are constant per quad; stock generated terrain interfaces and VV terrain/shadow interfaces now use flat interpolation. Stock vertex fog avoids redundant lengths for inactive fog/fade; VV normal normalization follows fully fogged early exits, and non-water translucent fragments skip an unused direction normalization. Existing Java pack shaders are untouched.

## Tests and telemetry

`terrain_gpu_work_selftest` on the null backend: two quads swap in a 26-quad mixed translucent mesh, uploading 160 instead of 2080 bytes; exact readback; 65 subsequent stationary scans skipped; same-connectivity replacement preserves cave visibility. Mixed packed layouts and previous GPU terrain tests remain covered.

`translucent_ranges_selftest`: 50,000 randomized permutations and clipped upload range sets. Synthetic fragmented-range model: 3,186,704 full-layer quads versus 2,384,020 uploaded quads. Not an in-game trace.

`gpu_fractional_filter_selftest.py`: 20,000 fractional bloom model comparisons, maximum double-precision difference 8.89e-15; 50,000 packed-depth comparisons (216,851 to 145,237 logical word loads); generated flat interface checks. The packed-depth load count is a CPU model, not physical GPU memory transactions.

Benchmark JSON adds `translucent_upload_bytes`, `translucent_full_upload_bytes` (whole-layer baseline for the changed chunks actually processed), `translucent_sort_scans` and `translucent_upload_copies` (buffer write requests). Compare identical scenes, settings and camera paths. No full native build, native shader execution or hardware timing available in this environment. Regenerate shaders before building.
