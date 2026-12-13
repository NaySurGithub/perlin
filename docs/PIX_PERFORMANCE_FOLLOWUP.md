# PIX performance follow-up

The supplied perlin6.csv contains 226 top-level GPU events totaling 2.927 ms of EOP-to-EOP event durations. ExecuteIndirect accounts for 2.220 ms (75.9%), direct indexed draws for 0.333 ms, clears for 0.326 ms, and entity skinning for 0.031 ms. This is an event-duration sum, not a measured frame time. Nested events are excluded from the sum. The capture does not label every rendering pass.

CPU-selected built-in terrain and shadow draws on D3D12/Vulkan can now reuse the existing 16-bit local quad indices when every run fits. Otherwise the original 32-bit path is preserved. D3D12 CPU terrain batches of two or three runs use direct draws instead of allocating an indirect argument buffer. These choices do not change terrain detail. The crossover is a heuristic and should be measured on target hardware.

For A/B comparisons, set PERLIN_NO_CPU_LOCAL_INDICES=1 or PERLIN_NO_SMALL_DIRECT_DRAWS=1 to disable the respective optimization; unset the variables to restore the defaults. Set PERLIN_GPU_MARKERS=1 for optional pipeline markers in a subsequent PIX capture. Compare identical scenes, resolution and render distance, with both GPU event timing and CPU/frame statistics.

Verification: standalone CPU terrain index test (100,000 randomized cases), Windows identifier, layering and portability checks passed. Full client build and real GPU performance/correctness remain unverified. Use the matching updated Conduit checkout.
