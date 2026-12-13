# Built-in visual shader rewrite

This revision replaces the old shared terrain lighting response with independently authored Vibrant Visuals and experimental software RTX surface models. The supplied Java pack was used only as a visual and feature reference; its code, assets and license are not incorporated.

## Important correctness fixes

* Shader settings now read all 36 supported uniform slots instead of stopping at 32. This restores pixel shadows, light shafts, indirect lighting and the adaptive ray-quality setting.
* Switching built-in shaders invalidates shadow configuration and temporal history. RTX availability is checked against actual native programs; fallback is reported in the F3 overlay.
* Known-air sections of complete chunks are represented as air. Water cells are transmissive to opaque visibility queries. Unknown/unloaded terrain remains unknown. The 64-cubed ray volume includes a face-specific material table (512 x 896 RGBA8, 1.75 MiB total).

## Appearance and performance

* Vibrant: warm directional lighting, cool sky illumination, foliage transmission, localized texture relief, new exposure/color response, pixel-aligned shadows, integrated block-cloud volume, and depth-dependent water absorption with Fresnel reflections and glints.
* RTX: separate material response and settings, bounded world-space direct visibility, short-range diffuse occlusion/bounce, selected material reflections and world-space water reflection queries. Raster shadows remain a fallback for unknown/distant geometry. Surface color of reflected geometry uses its actual top/side/bottom atlas face with approximate tint and emission.
* Both share atmospheric and some water/sky infrastructure. The renderer avoids a redundant raster cloud pass and uses bounded cloud-cell traversal. Expensive relief and ray queries are restricted to eligible nearby surfaces, with adaptive ray distance retained.

## Preflight before a full build

From the Perlin repository, using the previous round's Conduit checkout and an existing Slang compiler:

```
python tools/builtin_shader_preflight.py --slangc "C:/path/to/slangc.exe" --conduit "../conduit-main" --targets spirv
```

The validation pack is not a replacement for the full client shader pack. The preflight compiles built-in stages and requires the software RTX variants; it also checks indexed-atlas variants on Vulkan/DXIL. It fails on a native shader compiler error instead of silently accepting an omitted experimental variant. `--targets dxil` requires the appropriate DXC library path if not already available. Run the normal build only after the preflight succeeds.

In the client, select the desired built-in preset again. F3 should report `Vibrant Visuals: shadows active` (in a lit overworld with shadows enabled), or `RTX software: world rays ready, Q0/1/2`. `RTX unavailable (fallback)` means native ray variants were not loaded. Test the same world, position, time and settings for screenshots. Use the existing frame comparison utility for visual comparisons and PIX for timings.

## Limits

This is not a complete geometry path tracer or a verified pixel-identical Java shader implementation. The ray volume remains camera-local and rays have bounded distances. Entities, arbitrary partial/cutout geometry and general transparent intersections are not represented; materials and indirect light are approximations. Temporal sampling is not a dedicated ray denoiser. The Java tessellation translator is still not implemented (including Derivative's required stages); the error now explains that distinction. Native Slang compilation, complete client builds, GPU rendering, appearance parity and actual performance require hardware/toolchain verification. No claim of measured FPS improvement is made.
