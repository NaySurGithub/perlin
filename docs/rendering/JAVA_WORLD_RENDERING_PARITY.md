# Java-derived FOV, foliage tint and view distance

Continues the HUD & Animation Parity source. The supplied reference is Minecraft Java 26.3, SHA-256 `4508d006323f24fa02876310c192d739af56516eb259000ac50f0909a68c9a2d`. The implementation was written in Perlin's native C++/shader paths, using the reference JAR's method bytecode and numeric biome data. No client JAR, original font files, resource-pack images or Java source are included in this update.

## FOV

The existing `fovEffects` config setting is enabled by default and displayed as **FOV Affects Gameplay**. `AbstractClientPlayer.getFieldOfViewModifier` supplies the movement ratio, flying multiplier, bow-draw narrowing and first-person scope target. `Camera` supplies the 20 Hz half-step interpolation and clamp. The implementation uses local predicted movement attributes and the session's walking-speed reference. `GameRenderer` supplies the fluid FOV factor; Perlin uses its existing medium state. This changes the projection, not movement or input physics. Existing zoom and server camera controls are retained. The toggle is binary; it does not add Java's fractional accessibility slider. Existing explicitly disabled configs remain disabled. Death FOV and exact integration with fluid transitions, spyglass and server camera behavior have not been verified in a running client.

## Foliage

`BlockColors` registers vanilla spruce and birch fixed tints, biome-driven oak/jungle/acacia/dark oak/mangrove/vine, dry leaf litter, and untinted variants. `tools/gen_java_foliage_reference.py` derives 67 numeric biome records from the reference JAR, including fixed swamp and pale-garden colors and dry foliage. Biome-name aliases support common Bedrock legacy identifiers. `BiomeTints` uses the numeric table for recognized vanilla biomes and honors recognized explicit pack biome colors and overridden colormaps where the Java biome does not specify a fixed tint. Unknown biomes retain the existing fallback path. The terrain mesher, representative distant colors and block particles use the new selection rules. The earlier saturation-based skip is not used for recognized vanilla foliage textures. Existing textures, lighting, biome blending, resource-pack policy and renderer differences still affect final appearance. This is a tint correction, not a native pixel comparison.

## View distance

`ChunkTrackingView.isInViewDistance`, called by `SectionOcclusionGraph.isInViewDistance`, applies `max(abs(delta)-1,0)` independently on both axes and compares the sum of squares strictly against radius squared. The native helper and CPU and GPU cull paths now use that footprint. Mesh scheduling uses the wider Java tracking margin of two for prefetch; a radius change invalidates the scheduling queue immediately. The requested radius remains 2–128, and the server's granted radius limits the effective value. The debug overlay displays requested, effective and granted radii; the settings slider identifies a smaller server grant. The existing optional `PERLIN_ADAPTIVE_DISTANCE` override may still reduce the effective distance if deliberately enabled. The debug fill probe uses the same footprint. Java's vertical section culling, server generation, fog and occlusion behavior are not established by this horizontal comparison. Missing server chunks cannot be rendered.

At effective radii 6, 8, 12, 16 and 32, the helper includes 157, 257, 533, 921 and 3461 theoretical chunk columns respectively, before server availability, frustum, and occlusion. The regression compares the helper with an independent expression across radii 2 through 128 and checks the wider prefetch footprint and server caps. Shader source changes are not compiled in this environment.

## JSON UI

Dependent `%x`/`%y` dimensions now use constrained dimensions; sibling sizing is evaluated before fill allocation, and expression-valued ignored properties and priority stacks receive improved evaluation. Standalone layout and library tests passed. The software OpenGL visual harness still matches the three synthetic fixtures (806,400 pixels total). The representative mixed Solo SkyWars form still has overlapping controls; it is not a full server-payload capture, and the harness lacks one native shim control and one variable. No claim of complete JSON UI/DDUI or native screen parity is made. No server resource-pack files are added by this update.

## Reproduce

- `player_fov_selftest` (Java FOV and legacy native reference preservation)
- `java_world_parity_selftest` (foliage registry/fallback reference and view-distance math)
- `ui_layout_selftest`, `ui_library_selftest`
- `tools/ui_visual/verify.sh <output-dir>`
- `python3 tools/gen_java_foliage_reference.py <your-Java-client.jar> src/client/systems/blocks/JavaFoliageTable.inc`

See `java-world-validation/` for actual test logs. The standalone tests do not compile the full game, the resource-dependent biome loader, or the modified GPU shaders. The full Windows Direct3D 12 build remains unverified because dependencies and the native game runtime are unavailable in the test environment. Actual FPS, foliage screenshot parity and loaded chunk counts require testing the integrated client.
