# Vulkan resize recovery and singleplayer render distance

## Local server

Perlin no longer passes its current render distance as `view_distance` when starting the embedded server. The client already sends `RequestChunkRadius` on login and when the setting changes. Pair this Perlin checkout with the updated Perlite checkout using `-DPERLITE_SOURCE_DIR=...`. Perlite defaults to automatic negotiation for local worlds without a configured cap; explicitly configured `view-distance` in a world's server.properties and the new embedded `max_view_distance` option still apply. Older local Perlin builds passing a legacy `view_distance` hint are supported by the updated server.

## Vulkan surface handling

- The frame boundary owns surface resize, recreation and present-mode changes, not the middle of a recorded frame. Windows retains its native HWND during swapchain recovery.
- Successful resize requests are cached separately from actual acquired image dimensions. Failed requests do not become the cached size. A positive window extent and non-minimized state are required to begin presentation.
- Vulkan acquires its swapchain image before sizing attachments and planning render passes. All backends check that the planned extent, format and depth attachment match the acquired image. If the image changes late, only a clear pass is submitted and the image is presented rather than recording stale render passes against it.
- Generated frames are suppressed when their source dimensions or surface request are stale; history is invalidated on dropped frames.
- If a frame is skipped, pending ring-staged buffer writes are copied to persistent CPU staging before recycling the frame ring. Writes queued to destroyed buffers are discarded.
- Win32 child sizing uses the actual native client rectangle, avoids zero-sized/minimized child resizes, and retries sizing after restore or a failed child resize. The parent window remains the fallback when creation of a replacement child fails.

## Verification

`surface_resize_selftest` runs independently of graphics dependencies and is registered with CTest. It passed 10,000 simulated resize cycles, including failed resize/recreation, resize to a new extent, restoration at the same extent, replacement native window, acquisition failure, present-mode change, and mismatched image/depth/format rejection.

The full Perlin Windows build and live Vulkan driver tests were not performed. The external Conduit checkout was unavailable (GitHub DNS failure). The patch is confined to Perlin's surface integration; it does not change the backend's Vulkan semaphore/fence implementation or guarantee that backend-level failures are resolved. Reference: https://docs.vulkan.org/tutorial/latest/03_Drawing_a_triangle/04_Swap_chain_recreation.html

### Windows integration test

Extract both source archives beside each other, then from a Visual Studio developer shell in the Perlin checkout:

```
cmake --preset windows-clang-cl-fast -DPERLITE_SOURCE_DIR=../perlite-main -DPERLIN_BUILD_TESTS=ON
cmake --build build/windows-clang-cl-fast --target Perlin surface_resize_selftest
ctest --test-dir build/windows-clang-cl-fast -R surface_resize_selftest --output-on-failure
```

Select Vulkan in the video settings, or set `PERLIN_RENDERER=vulkan` before launch. For the affected system, enable `PERLIN_GPU_VALIDATION=1` for a diagnostic run if the Vulkan validation layers are available (do not use validation for FPS measurements). Repeatedly drag window edges, maximize and restore, minimize and restore, change fullscreen, move between monitors with different DPI, toggle VSync and frame generation, and resize with a server form or post-processing active. Verify that the log does not contain device loss or Vulkan validation messages; failed acquisitions should recover at a frame boundary. Test an embedded singleplayer world at 8 chunks, increase it to 16 and 24, reduce it to 4, then increase it again; compare the requested and granted values and check the terrain fills out as generation completes.
