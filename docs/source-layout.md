# Source layout

Perlin shares its application, screens, input, world rendering and resource systems between editions. Keep wire-format and edition-specific game rules at the session boundary. The UI should consume the common view model rather than duplicate screens for Java and Bedrock.

## Session implementation

`src/client/systems/multiplayer/GameSession.hpp` is the session interface. Its implementation is separated by responsibility:

- `GameSession.cpp`: connection, login, packet transport, session lifecycle and transfer.
- `session/GameSessionChunks.cpp`: chunk dispatch, worker synchronization, blob caching, streaming, LOD and chunk request scheduling. The dispatch-generation scope remains local to this translation unit.
- `session/GameSessionMovement.cpp`: movement packets, corrections, actions and respawn.
- `session/GameSessionEvents.cpp`: chat, sound, particles, local actors, skin updates and world clock.

The Java session follows the same division of responsibilities:

- `JavaSession.cpp`: connection lifecycle, world transitions, and clientbound packet dispatch.
- `session/JavaSessionWorld.cpp`: Java chunk decoding, block mapping and contextual block appearance.
- `session/JavaSessionMovement.cpp`: movement, client settings, interaction and digging packets.
- `session/JavaSessionInventory.cpp`: player inventory, window transactions, item views and creative picking.
- `session/JavaSessionEntities.cpp`: entity metadata and nametag rules.
- `session/JavaSessionSkins.cpp`: skin request scheduling, caching and publication. HTTP texture downloads remain in `JavaSkins.cpp`.
- `session/JavaSessionInternal.hpp`: small private helpers shared by those translation units.

Keep packet dispatch in one place so `tools/ci/audit_java189_client.py` can audit the complete protocol-47 registration set. All Java session translation units use the same strict floating-point compiler settings.

Edition-specific network behavior belongs in the protocol/session implementation, not in a second screen stack.

## Shader renderer

`src/client/systems/renderer/gpu/JavaPack.hpp` owns the shader pack lifecycle and resource state.

- `JavaPack.cpp`: loading, pipeline and program creation, GPU resource management and compute dispatch.
- `pack/JavaPackAtlas.cpp`: block and item mapping, atlas construction, tile updates and vertex conversion.
- `pack/JavaPackFrame.cpp`: frame setup, geometry gathering, shadow and terrain passes, sky, final output and GPU timing.
- `pack/ProgramHelpers.hpp`: private helpers shared by program creation and frame recording. Do not expose these as a public renderer API.

Register new GPU translation units in the GPU subdirectory's `CMakeLists.txt`. The main client uses recursive source discovery.

## Screens and HUD

- `screen/screens/InventoryScreen.cpp` builds native inventory/container scenes from `InventoryView`. Ordinary chests and other containers use this common path.
- `InventoryScreenUpdate.cpp` handles inventory interaction and session-driven view state. `CreativeScreenUpdate.cpp` handles the creative catalog and interaction loop.
- `ChestScreen.cpp` is the adapter for a resource pack that supplies its own chest namespace. It prepares custom layouts asynchronously; the native container remains available if a custom layout is unavailable.
- `PauseScreenOptions.cpp` owns the settings model selection and common menu interaction. `options/OptionsModel.hpp` defines the row model, `options/PauseVideoOptions.cpp` builds display and shader/pack settings, and `options/PauseInputOptions.cpp` builds input, sound, mod, skin and keybind settings.
- `ui/SceneKit.cpp` provides `ContainerBackdrop` for inventory, creative and authored chest screens. Place it at the viewport root, not in the centered content panel. Use `ScaledGuiExtent` for framebuffer-to-GUI extents so odd framebuffer sizes do not leave uncovered pixels.
- HUD text backplates are separate from screen dimming. `HudData.cpp` supplies text/animation bindings, `HudRenderers.cpp` renders native HUD widgets, and `BackdropPolicy.hpp` limits suppression of authored HUD backplates to text widgets. Keep functional slot graphics, bars and active chat controls intact.

## Regression checks

The existing `java189_gui_backdrop_selftest`, `java189_screens_selftest` and new `hud_text_background_selftest` cover shared backdrop geometry, GUI scale rounding, and independent text/backplate opacity. The web workflow's `web_wgsl_resources_selftest` covers both abstract and explicitly unsigned Tint resource bindings. Run full platform builds and exercise vanilla and server-authored layouts when changing these boundaries.
