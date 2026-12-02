# Terrain record and filter optimization

This update builds on the GPU shading optimization release. It is automatic and does not change user graphics settings or require environment switches.

- `TerrainRecordArena` replaces exact-size free lists with coalesced best-fit ranges and immediate tail trimming. Live indices stay stable; reclaimed slots are initialized when reused. Dirty uploads are clipped to the active record extent. Shadow slice boundaries are held stable within a build so tail trimming does not move the boundary between consecutive slices.
- Regular early Hi-Z culling stores its coarse classification in bit 1 of the visibility word and keeps previous visibility in bit 0. The late pass avoids repeating coarse radius, cave, and frustum tests and avoids loading rejected records. The late pass restores the original 0/1 history. The optional DX12 work graph retains its existing coarse-test path.
- Stock and VV RGSS filter paths can represent two groups of identical point samples by two actual rotated taps. Both mip levels retain identical sample weights for nested power-of-two grids. A conservative sampler rounding guard retains the four-tap path for ambiguous positions. Native filtering precision and timing require hardware testing.
- The batched depth-pyramid shader clamps edge coordinates once and omits a group synchronization after the last reduction when no lane reads the resulting shared memory. The CPU still issues the necessary inter-dispatch and final visibility barriers.
- Built-in stock bloom stages declare their single sampled input instead of scanning all shadow/post attachments. Non-additive passes discard their old attachment contents when a full-screen draw was queued. Missing pipelines, explicit pipeline-skip diagnostics, and unknown or fused input dependencies retain conservative behavior.
- Benchmark JSON records `terrain_record_slots_total` and `terrain_live_records_total`. Divide by `gpu_cull_frames` to compare mean candidate record extent and occupied records. These counters describe the record layout, not the number of shader invocations (culling may reuse previous commands).

## Validation

The CPU/null tests cover 100,000 mixed-size record updates, 100,000 RGSS samples with weighted texel comparisons at both mip levels, and 1.2 million visibility-history transitions. The terrain integration test exercises the real GPU-core and mesh-store code against Conduit's null backend, including 520 streamed-out chunks and surviving index counts. The synthetic allocation workload's cumulative scan extent decreased from 2,514,986,003 to 1,396,977,473 record slots. The synthetic RGSS workload decreased from 139,828 to 128,150 sample instructions. These are workload-model measurements, not measured hardware FPS gains.

Full native backend and shader compilation, rendered-image comparisons, and hardware performance tests are still required. The paired RGSS branch adds arithmetic and control flow, so actual benefit is device dependent. Use the same matching Conduit source and regenerate shader packs for this build.
