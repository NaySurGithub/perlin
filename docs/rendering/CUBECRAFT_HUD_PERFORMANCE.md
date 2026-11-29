# CubeCraft, HUD and performance follow-up

This builds on the prior Bedrock UI runtime archive. It uses the supplied extracted resource packs and log. It does not include the packs, original Minecraft executable or proprietary font.

## CubeCraft and resource pack lifetime

* Compile factory templates on first actual use, not recursively for every possible factory branch. Select conditional factory IDs, including array-valued expressions. Apply the same deferred compilation to HUD and screen paths.
* Resolve scroll views using the named content and viewport controls, clamp scroll offsets, size and position thumbs from scroll extent, and retain clip and input behavior.
* Resolve extensionless UI assets across PNG, TGA, JPG and JPEG with pack priority ahead of extension priority.
* Compare the ordered resource-pack stack when updating entity assets, rather than skipping a prefix merely because an earlier stack had the same number of entries. The log's missing definitions include 37 of 38 identifiers found in the second mounted CubeCraft pack. This addresses a concrete cross-server cache bug; live entity rendering is not verified.

## Performance

Same representative CubeCraft form fixture, software OpenGL harness, 518,400 framebuffer pixels. Before/after images in cubecraft-validation are from the optimization pass before the final HUD/animation corrections. Exact image comparison: zero differing pixels. Eager compiled template nodes 348,323; deferred 4,830. First template compilation 7,025.19 ms versus 0.75 ms initial compilation plus 64.42 ms evaluation/lazy compilation (eager evaluation 29.81 ms). Timings are single harness runs, not network latency or FPS measurements. Warm 80-frame CPU evaluate/emit medians 4.25 ms vs 4.03 ms; p95 5.66 ms vs 4.86 ms. One vanilla progress-bar texture is missing from the fixture. The shim is not a full vanilla resource pack.

Other changes: bounded expression/dimension syntax caches, cached text/image measurements per layout pass, less allocation in draw batching, reduced redundant hit tests, world draw list copy removed. GPU mesh reuse matches unchanged geometry even if batch indices shift. In a synthetic ownership stress test, 10,000 replacements stayed at 31 active meshes, released all at close, and required 10,030 instead of 310,000 uploads; inserting a batch before 100 existing ones uploaded only the new batch. Not a GPU benchmark.

## HUD notifications and MinecraftTen

Keep raw chat messages with stable instance IDs and packet age, independent of wrapped chat lines. Expose the actual chat collection and factory to pack-authored HUD additions rather than replacing every chat factory with the built-in chat renderer. Evaluate visibility predicates on ordinary chat before wrapping. The SwimGG pack controls its own feed/toast placement, content, clipping and animation, and its routing prefixes are consumed by the pack's expressions. This is not hardcoded to the Swim prefix. The native editable chat history remains native; arbitrary custom history card rendering is not fully implemented.

MinecraftTen discovery checks the user's own Perlin font directory, executable directory, explicit PERLIN_TEN_FONT or PERLIN_BEDROCK_ROOT and readable standard Windows Xbox/Store and Linux install paths. On Windows, place a font from your installed copy at `%APPDATA%\\Perlin\\font\\minecraft-ten.ttf` if automatic discovery fails. No font file is bundled. Actual font rasterization and Windows install discovery have not been tested here.

## Title, subtitle, action bar and animations

Use independent monotonic packet-receipt timelines at 20 ticks per second. A subtitle updates a visible title or is retained for a subsequent title without restarting the timer; a title starts its own phase timer; expiry clears the title/subtitle; action bar lasts 60 ticks independently. Set durations handles negative fields as unchanged and restarts active title timing. Clear/reset target title/subtitle, reset restores defaults 10/70/20. These are explicit implementation choices for the compatibility model and require side-by-side native packet traces to confirm exact Bedrock semantics, including reset and actionbar fade. HUD rebuilds no longer control the timing.

Interpolate compatible layout dimensions without discarding units (including percent of children). Preserve entrance/exit event sequencing and prioritize the newest started transition over a completed earlier animation. Server form response is sent immediately, and the visual overlay is retained while an exit animation runs (bounded to 2 seconds; input disabled during exit). Other screen stacks, every animation type/easing/event and native focus behavior are not fully verified.

## Validation scope

The source has standalone C++ layout, binding, animation, title, mesh and data-store tests and an Xvfb OpenGL visual harness. The provided Windows Minecraft executable and the full Perlin Direct3D 12 client were not executed; external build dependencies are unavailable. No claim of complete 1:1 parity or maximum FPS. Remaining specialized native renderers, Ore UI/DDUI and other previously documented gaps still apply.

Final visual pass: actual SwimGG HUD layer rendered with two synthetic feed messages and one toast. Scene inspection confirms the routing prefix is absent from emitted labels, ordinary chat is not emitted as a notification, and the desktop feed is in the bottom-right corner. No missing textures or controls were reported for this HUD fixture. All three final synthetic exact-pixel tests also passed (806,400 total pixels, zero differences). The new transition and chat-routing regression test passed.
