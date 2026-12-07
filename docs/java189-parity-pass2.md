# Java 1.8.9 parity audit: collision, inventory and text

This update builds on the previous movement and entity-collision fixes. Reference: the supplied Minecraft 1.8.9 client JAR (SHA-256 `14f0d96d1a56fb4f5c3b2233d00699525893fe5ce3dcf181e7de59120595d298`). No game binaries are included.

## Changes

- Cocoa collision bounds follow the growth stage and facing, as in the reference class `afu`. Cocoa is not an opaque cube.
- Cobblestone walls use one collision box, including narrower straight connections and 1.5-block collision height (`akl`).
- Signed written books stack to 16; writable books still stack to one (item registry `zw`).
- Translate Java's 25 registered enchantment IDs (`aci`) only for tooltip display. Raw NBT IDs remain unchanged. Suppress the modern attack-speed tooltip in Java mode.
- Java legacy text formatting is normalized separately from Bedrock. Java blue, underline, strikethrough and color-reset behavior are preserved, and text decorations flow into UI scene runs. Chat components with explicitly disabled inherited styles no longer retain those styles. Common English translation keys use the patterns in the reference `assets/minecraft/lang/en_US.lang`.
- Fix missing edition flag in the creative view from the previous update and use Java-specific inventory tooltip selection.

## Verification

Standalone C++23 test builds and executions completed successfully for `java189_parity_selftest` (254 checks), `java189_inventory_selftest` (87 checks), `java189_world_selftest`, `java189_mining_selftest` (24 checks), `java189_wire_selftest` (208 checks), and `format_codes_selftest` (including scene-format regression). Syntax-only checks passed for `SceneView.cpp` and `ItemTooltip.cpp`.

The unit tests verify fixtures, not a complete differential simulation against a running Java client. The full client build and integration syntax checks require external dependencies and generated protocol headers not available in the test setup. Live multiplayer, rendered screenshots, and WebAssembly execution were not tested in this pass. Unknown translation keys still fall back to their keys; 3D nametag text decorations and full legacy attribute tooltip parity remain incomplete. These changes are for vanilla protocol and behavior compatibility, not an assurance about multiplayer server acceptance.
