# Perlin

A cross-platform Minecraft: Bedrock Edition client written in C++23. It speaks the Bedrock protocol (generated from `protocol/`), renders through [conduit](https://github.com/theperlinproject/conduit) and SDL3, and runs WebAssembly plugins through [perlin-api](https://github.com/theperlinproject/perlin-api).

## Compatibility and performance source bundle

This tree includes the Bedrock movement, item, camera, inventory and packet corrections documented in [the compatibility notes](docs/protocol-audit/BEHAVIOR_FIXES.md), together with the [chunk and rendering optimizations](docs/performance/README.md). Conduit is maintained and distributed separately in its own repository. [Validation and Windows build instructions](docs/protocol-audit/VALIDATION.md) distinguish completed tests from platform checks.

## Layout

| Path | Contents |
|------|----------|
| `src/client` | the game client: screens, input, player, entities, UI, resource packs, plugin manager |
| `src/network` | transports (RakNet, NetherNet), authentication, packet handling |
| `src/world` | level, chunk and block data |
| `src/render`, `src/shaders` | chunk meshing and shader sources |
| `src/util` | shared helpers: strings, paths, file I/O, logging, JSON |
| `protocol/`, `tools/protogen` | protocol specs and the codec generator run at build time |
| `tests/` | self-tests, built with `-DPERLIN_BUILD_TESTS=ON` |
| `docs/` | user and platform references; `platforms.md` lists supported platforms, `plugin-host.md` describes the plugin host |

Platforms and what each one ships are in `docs/platforms.md`. Initial 32-bit Android builds are described in `docs/android-arm32.md`. Android x86_64 builds use `Perlin-android-x64.apk`; experimental OpenBSD and NetBSD builds are described in `docs/bsd.md`. To contribute, see `CONTRIBUTING.md`.

## Singleplayer and the server

New singleplayer worlds default to the official Bedrock Dedicated Server (BDS). To opt into the embedded [Perlite](https://github.com/theperlinproject/perlite) server instead, open **Create New World > More > Software** and select **Perlite**. Existing Perlite worlds retain their backend; new BDS saves carry a `.perlin-software` marker. Keep that marker when moving or backing up a save.

For BDS, select **BDS** and create or open a world. Review the inline Minecraft EULA and download notice on the world screen, and sign in with a Microsoft account. Creating or playing a BDS world records consent without an extra SDL dialog. Perlin automatically downloads the pinned compatible official BDS archive over HTTPS, verifies its SHA-256, extracts it and starts it. The verified archive is cached in `singleplayer/.bds-cache` and shared by all BDS worlds; no manual download or extraction is required. Use a dedicated copy of BDS for Perlin: Perlin manages its `server.properties`, launches and stops the server, and runs without a separate console window, and forwards stdout/stderr to `perlin.log` with a `[bds]` prefix. The signed-in account is granted operator through `permissions.json` and is the only entry in the managed `allowlist.json`; the local server is configured for one authenticated player. Use a current BDS release supporting NetherNet, and restrict incoming network access to the server using the host firewall. Native process launching is implemented for 64-bit Windows desktop and x86-64 Linux; compatible Windows ARM64 systems rely on their OS x64 emulation. Linux ARM64 release builds now include a private [Box64](https://github.com/ptitSeb/box64) runtime and x86-64 C++ guest libraries alongside Perlin. No system-wide Box64 installation or binfmt registration is required. Native glibc Linux source builds also enable the private Box64 build on ARM64, RISC-V 64 and LoongArch64; see [BDS runtime](docs/bds-runtime.md) for guest libraries and validation status. BDS itself is not redistributed with Perlin; it is downloaded from Minecraft.net only after consent. BDS cannot be launched directly on all targets (including web, Android, Xbox UWP, iOS, macOS and BSD); select Perlite on those targets. Fresh BDS flat, hardcore, bonus chest and structures-disabled creation settings are not currently supported; use Perlite for those settings. The launcher does not silently switch a world's backend.

BDS creation includes **More > Game Rules**, **Experiments**, and **Server Properties**. Creative mode enables cheats by default. Server properties are validated and persisted per save; identity, networking and privacy settings remain managed by Perlin. Selected game rules and experiments are applied to the new BDS-generated `level.dat` after a clean server shutdown, with a preserved backup, before the first player joins. Experimental terrain already generated during initialization is not regenerated. The exact supported experiments are BDS-version-dependent.

The build fetches Perlite and links its `perlite_embed` library into the client. Set `PERLITE_SOURCE_DIR` to a local checkout, `PERLITE_TAG` to pin a revision, or `-DPERLIN_SINGLEPLAYER=OFF` to omit the embedded server. Perlin does not ship a standalone dedicated server executable.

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
