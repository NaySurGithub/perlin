# Java column ingestion and renderer stability

This change builds on the shader parity revision. The existing Java protocols
(1.8.9, 1.12.2, and 1.20.1) share an atomic column publication path. Native
Java cell order is retained during preparation, with one world-lock acquisition
for block storage, raw states, biomes and lighting. Legacy partial updates
retain untouched states and lights; stale generation/incarnation writes are
rejected. Context-dependent appearance and block entities still finish before
marking a column complete.

Adaptive occlusion retains a measured decision for comparable workloads instead
of alternating during minor camera/mesh changes. Interrupted experiments have
a cooldown; late and duplicate timing samples cannot complete a different trial.
CPU/GPU crossover experiments also cache near-tie results. Programmable full
shadow passes reuse CPU draw ranges while the mesh epoch and translucent policy
match. This does not reuse the shadow image or frame-local indirect buffers.

Focused validation: java_column_batch_selftest, occlusion_stability_selftest,
renderer_cost_selftest and pack_visibility_selftest; portability and Windows SDK
identifier scans. These validate data layout and policy behavior, not live FPS or
native shader rendering. The Windows build, full protocol/gameplay parity, and
native GPU testing of all packs remain outstanding. No new Java protocol or
Conduit backend is introduced by this increment.
