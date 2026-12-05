# Perlin

A cross-platform Minecraft: Bedrock Edition client written in C++23. It speaks the Bedrock protocol (generated from `protocol/`), renders through [conduit](https://github.com/theperlinproject/conduit) and SDL3, and runs WebAssembly plugins through [perlin-api](https://github.com/theperlinproject/perlin-api).

## Compatibility and performance source bundle

This tree includes the Bedrock movement, item, camera, inventory and packet corrections documented in [the compatibility notes](docs/protocol-audit/BEHAVIOR_FIXES.md), together with the [chunk and rendering optimizations](docs/performance/README.md). Conduit is maintained and distributed separately in its own repository. [Validation and Windows build instructions](docs/protocol-audit/VALIDATION.md) distinguish completed tests from platform checks.

## Layout

| Path | Contents |
|------|----------|
| `src/client` | the game client: screens, input, player, entities, UI, resource packs, plugin manager |
| `src/network` | NetherNet transport, authentication, packet handling |
| `src/world` | level, chunk and block data |
| `src/render`, `src/shaders` | chunk meshing and shader sources |
| `src/util` | shared helpers: strings, paths, file I/O, logging, JSON |
| `protocol/`, `tools/protogen` | protocol specs and the codec generator run at build time |
| `tests/` | self-tests, built with `-DPERLIN_BUILD_TESTS=ON` |
| `docs/` | user and platform references; `platforms.md` lists supported platforms, `plugin-host.md` describes the plugin host |

Platforms and what each one ships are in `docs/platforms.md`. Initial 32-bit Android builds are described in `docs/android-arm32.md`. Android x86_64 builds use `Perlin-android-x64.apk`; experimental OpenBSD and NetBSD builds are described in `docs/bsd.md`. To contribute, see `CONTRIBUTING.md`.

## Singleplayer and the server

Singleplayer uses the embedded [Perlite](https://github.com/theperlinproject/perlite) server exclusively. New worlds use Perlite automatically, with no external server download or emulator. Previously marked external-server saves remain visible for backup or explicit deletion; Perlin will not open or silently convert them. Existing downloaded server files are left untouched.

The build fetches Perlite and links its `perlite_embed` library into the client. Set `PERLITE_SOURCE_DIR` to a local checkout, `PERLITE_TAG` to pin a revision, or `-DPERLIN_SINGLEPLAYER=OFF` to omit the embedded server. Perlin does not ship a standalone dedicated server executable.

### Modded singleplayer worlds

Install a Perlin WASM mod normally and declare `"target": "server"` in its manifest, or `"target": ["client", "server"]` for a mod with both roles. Enable the mod and approve its requested API permissions in the Mods screen. When a local world opens, Perlin supplies the enabled, approved server mods to Perlite. Server-only mods do not run in the client VM; dual-target mods have independent client and server instances. Server-side data is stored per world in `perlite_mods/<mod-id>`. Reopen a world after enabling, disabling, or updating mods. Remote multiplayer servers are not modified by this mechanism.

This release requires the accompanying BDS-independent Perlite revision. Extract the Perlin and Perlite source archives into adjacent `perlin-main` and `perlite-main` directories, or set `-DPERLITE_SOURCE_DIR=/path/to/perlite-main`. For GitHub builds, publish the updated Perlite first or point `PERLITE_TAG` at its commit. The regular client asset pipeline is unchanged.


## Building

| Preset | Use it for |
|--------|------------|
| `windows-clang-cl-fast` | everyday Windows builds: Ninja, every core busy, no link-time optimisation |
| `windows-clang-cl` | Windows release builds with LTO and the extra optimisation flags (much slower to link) |
| `windows-vs-clangcl`, `windows-vs2026-clangcl` | a Visual Studio 2022 or 2026 solution |
| `unix-ninja-fast` | everyday Linux and macOS builds |
| `unix-ninja` | Linux and macOS release builds with LTO |

```sh
cmake --preset windows-clang-cl-fast
cmake --build build/windows-clang-cl-fast
```

Run the Windows presets from a Developer PowerShell (or let Visual Studio / VS Code set up the environment). Use the `clang-cl` that ships with Visual Studio ("C++ Clang tools for Windows" in the installer): a standalone LLVM that is older than your Visual Studio's C++ library fails during configure with "Cannot compile simple program using std::filesystem".

### Built-in video exporting

Release builds link a cached FFmpeg 7.1.6 SDK into Perlin rather than bundling an FFmpeg executable. On Windows, install MSYS2 with `make`, `diffutils` and `mingw-w64-x86_64-nasm` and run CMake from the matching MSVC developer prompt. Set `PERLIN_MSYS2_ROOT` if it is not at `C:\msys64`; an existing compatible static SDK may also be supplied with `-DFFMPEG_ROOT=...`. A normal rebuild reuses the SDK. See [Replay Studio](docs/REPLAY.md#ffmpeg-and-platform-encoders) for codec availability, optional imported-media support and FFmpeg distribution requirements.

## Native game performance

Perlin requests a foreground performance policy by default. See [native OS performance settings](docs/rendering/OS_GAME_PERFORMANCE.md) for the `auto`, `high`, and `off` modes, GPU preferences, and benchmarking instructions.

## Android storage

Perlin keeps all of its files in **Internal storage › games › Perlin**. On first launch it asks for "All files access", which puts worlds, texture packs, shader packs, screenshots, logs and settings where any file manager or a PC over USB can reach them, and moves anything already in the private folder there. Perlin always uses this folder and asks again on launch until the access is granted.

## Rendering / separate Conduit dependency

Perlin renders through the independent [Conduit repository](https://github.com/theperlinproject/conduit). **No Conduit source is bundled in Perlin.** Push the companion Conduit archive to that repository first, then build this Perlin archive. By default CMake fetches Conduit from `main`. For reproducible builds, pin `PERLIN_CONDUIT_TAG` to the pushed Conduit commit.

| Cache variable | Default | Effect |
| --- | --- | --- |
| `PERLIN_CONDUIT_DIR` | empty | Build from a separate local Conduit checkout |
| `PERLIN_CONDUIT_TAG` | `main` | Revision fetched from the Conduit GitHub repository |
| `CONDUIT_BUILD_TESTS` | `OFF` | Also build Conduit's tests |

Local sibling checkout example:

```sh
cmake --preset windows-clang-cl-fast -DPERLIN_CONDUIT_DIR=../conduit
```

This option does **not** copy or vendor Conduit into Perlin. If your build directory previously cached `PERLIN_USE_BUNDLED_CONDUIT`, it is ignored; use a fresh build directory when switching sources.

## Mod API

The plugin SDK, the schema it is generated from and the host core that runs plugins live in [perlin-api](https://github.com/theperlinproject/perlin-api). CMake fetches its `main` branch automatically, so Perlin always builds against the current API.

| Cache variable          | Default | Effect                                                    |
|-------------------------|---------|-----------------------------------------------------------|
| `PERLIN_API_SOURCE_DIR` | empty   | build a local perlin-api checkout instead of fetching one |
| `PERLIN_API_TAG`        | `main`  | the perlin-api revision to fetch (a branch, tag or commit) |

```sh
cmake --preset <preset> -DPERLIN_API_SOURCE_DIR=../perlin-api
```

Plugins declare the API revision they were built for and keep working on later games: see `docs/versioning.md` in perlin-api. The prebuilt plugin binaries in `tests/data/plugins` are loaded by `mod_selftest` (part of `PERLIN_BUILD_TESTS`).

How Perlin hosts plugins (lifecycle, states, permissions, engines) is in `docs/plugin-host.md`.

For windowless clients, replay automation and the MCP bridge, see [Headless developer mode](docs/HEADLESS.md).

## Mod API revision 4

See [revision 4 graphics and host changes](docs/MOD_API_GRAPHICS.md) for the matching SDK, build instructions, batching, retained graphics and verification.

See [expanded revision 4 subsystem support](docs/MOD_API_EXTENSIONS.md) for new host functionality and test limits.

### Xbox Dev Mode (experimental UWP port)

The `xbox` job in the Build GitHub Actions workflow targets the actual x64 Perlin game for native
AppContainer sideloading. The companion Conduit repository must contain its
native WindowsStore backend; Perlin does not transform its dependency sources.
Commit Conduit first, or build locally with `-ConduitDir` pointing to the separate
source tree. See [Xbox build and deployment](docs/xbox-dev-mode.md).
Windows compilation and Xbox hardware validation are still required.


## Native frame generation

See [native frame generation integration and validation](docs/native-frame-generation.md).

### Player geometry and UI compatibility

Actor runtime-ID reuse, skin cache identities, custom skeleton selection, legacy geometry inheritance, nametag rendering and server-pack UI cache invalidation have been revised. The renderer preserves intentionally layered custom skins and avoids forcing classic Java poses onto unrelated skeletons. These changes require in-game validation with actual affected player skins. No server resource packs are bundled.

### Pack, input and HUD compatibility

- ZIP and MCPACK resources use a shared native/Java root discovery policy, including hybrid Java UI subtrees. Native files take priority over Java translations in the same pack; higher-priority packs take priority across alternative texture paths.
- During captured gameplay the existing `MouseButton` event is dispatched for physical input without cursor capture by a mod; cancellation requires the control permission, releases always clear held input, and injected sprint holds work in toggle sprint mode. This is a host behavior change, not a new API revision.
- Multiplayer uses NetherNet exclusively. Existing transport preferences migrate automatically. Servers without compatible NetherNet signaling cannot be joined.
- Pack HUDs retain native title templates and actionbars; HUD glyphs follow resource stack priority, horizontal stacks measure their cross axis correctly, and screen effect animations are independent of pack HUD nodes.

Focused local verification: archive/folder pixel comparison of both supplied packs using a minizip/libpng compatibility harness; input edges with a local queue compatibility harness; UI layout and library tests; screen animation math and title timeline tests; Xbox CMake dependency fixtures. Full native client builds and live server screenshots are not yet verified.

### Runtime UI fonts

Perlin retrieves `MinecraftTen.ttf`, `MinecraftSeven.ttf` and `MinecraftFive-Regular.ttf` from
[Mojang's archived web-theme-bootstrap repository](https://github.com/Mojang/web-theme-bootstrap/tree/main/assets/fonts)
on a background asset worker. The files are cached in `fonts/mojang-web-theme` under the Perlin data directory
and reused offline. Missing fonts use the existing bitmap fallback; installed or manually supplied Minecraft Ten
fonts retain priority. JSON UI selects the vector faces explicitly by `font_type`. Ordinary Bedrock bitmap text
and resource-pack glyphs are unchanged. These are website font assets, not a guarantee of identical game-font
metrics; confirm applicable Mojang font usage rights before distributing or deploying the client. No font binaries
are included in the source tree.
