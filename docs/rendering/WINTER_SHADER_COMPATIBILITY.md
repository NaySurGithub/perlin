# Winter resource stacks, biome weather and Java shader targets

This update is based on the preceding `perlin-shader-samples-refresh.zip` source.
No Conduit changes are required on top of `conduit-java-backend-continuation.zip`.

## Resource stacks

The supplied server resource pack archive contains two 127x36 textures with the
same resource path: `textures/entity/hive/hub/logo.png`.

* The Hive: Hub (`f619bf63-ae21-3658-a2e9-3e922e7ef21c`) supplies the yellow logo.
* The Hive: Hub Winter (`7be818c9-c4fc-35f6-a902-7fb2b8687db9`) supplies the blue logo.

The hub entity definition refers to the shared path through `Texture.default`;
there is no special seasonal MoLang selector for this override. Use the server's
ResourcePackStack ordering and exact UUID/version instead of the ResourcePacksInfo
download order. Do not publish the download list before the stack arrives. The
legacy validation-only flow retains its existing offer-list fallback. Texture
resolution and entity overlay loading already give later applied packs precedence.
The stack is logged in application order. Unmatched downloadable entries are logged;
subpack selection and concurrent versions of the same UUID are not implemented here.

## Weather

Store server-provided biome climate definitions by numeric biome ID. A server climate
is authoritative for Bedrock; use local climate data and the existing vanilla biome
name mapping when there is no server definition. Dry biomes have no precipitation;
precipitating cold biomes below 0.15 use snow. Java retains its existing approximate
altitude adjustment. `0xff` repeated biome sections now reuse the preceding biome
storage rather than silently retaining plains. The same camera climate feeds shader
uniforms and avoids ordinary rain audio in snow/dry biomes. Column height caching
and the bounded per-frame weather refresh budget are retained. No server-specific
season override has been added. The existing 8-bit chunk biome storage and legacy
compressed biome-definition handling remain limitations.

## Java shader compatibility

Allocate shadow color attachments in the shadow namespace, not colortex. Use the
linked shader's fragment-location mapping for terrain, custom entities and sky
passes. Reject invalid, missing or aliased physical render targets rather than
substituting colortex0 or compacting shadow attachments. Untagged fragment programs
get conservative output allocation planning. Depth-only shadow passes remain legal.
Failed required terrain passes now mark the frame incomplete rather than producing
a misleading final image. This does not implement D3D12 tessellation or guarantee
that complex shader packs render correctly on any particular GPU.

## Validation

`winter_rendering_selftest` (587 checks) exercises production biome storage decode,
repeat markers, truncated palettes, climate selection, exact stack ordering and
attachment mapping. `shader_usage_selftest` also passed. Previously built unchanged
translator geometry, tessellation, sampler and cache self-tests passed on rerun.
The portability, session ownership and Windows SDK identifier checks passed. The
existing block/resource module cycle and dependency violation remain unchanged.

To run the new tests in a configured build:

```
cmake --build build --config Release --target winter_rendering_selftest shader_usage_selftest
ctest --test-dir build -C Release -R "winter_rendering_selftest|shader_usage_selftest" --output-on-failure
```

After building on Windows, check the `packs` stack log and `bedrock` climate count
when joining The Hive. Confirm the winter pack is selected with precedence over the
base pack, and that the biome definitions/chunk palettes describe cold precipitation.
Test warm, dry and snowy biomes on other servers as well. The live Hive session and
native shader rendering/FPS could not be tested in the development container.
