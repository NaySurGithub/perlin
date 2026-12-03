# Perlin's private BDS runtime

New singleplayer worlds default to BDS. **More > Software > Perlite** explicitly opts in to the embedded server. Existing worlds retain their backend. The compatibility runtime is chosen automatically and is not a third server implementation.

## Linux ARM64 release packages

The ARM64 build job builds Box64 v0.4.4 from its upstream source and packages it alongside the native Perlin executable. The package layout is:

```
Perlin
bds-runtime/
  box64
  version.txt
  guest-libs/
    libstdc++.so.6
    libgcc_s.so.1
  licenses/
    Box64-LICENSE.txt
    guest-packages.txt
    ... distribution copyright and license files ...
```

The directory travels with ZIP, Debian and AppImage packages. It is deliberately outside `lib/`, which packaging removes, and outside the writable world directory. The game resolves it relative to the running executable, not the current working directory or PATH. No root privileges, global Box64 installation, `binfmt_misc` registration, or global configuration changes are made by Perlin. Box64 is a child process; Perlin, Conduit and networking remain native. BDS runs with the singleplayer working directory and uses the existing local NetherNet connection and shutdown handling.

Select BDS in the world creator and sign in with a Microsoft account. The Create/Play screens display the Minecraft EULA and Microsoft Privacy Statement links, with inline notice of consent to BDS downloads. Creating or playing a BDS world records consent without an extra SDL dialog. Perlin then installs the official **Linux x86-64** archive automatically (Windows uses the official Windows x86-64 archive). Box64 starts the same Linux archive on ARM64. BDS is not redistributed with Perlin. The ARM64 runtime still depends on a compatible native glibc userspace and host libraries such as libcurl, OpenSSL and zlib; the Debian package declares these dependencies. The AppImage does not bundle a complete Linux OS. Box64 compatibility can vary by BDS release, CPU and OS page size.

The ARM64 runtime uses Box64's dynamic recompiler with a conservative strong-memory setting (`BOX64_DYNAREC_STRONGMEM=2`) for the server's multithreaded workload. It enables DynaCache in `singleplayer/.box64-cache` with a 512 MiB target limit. If the cache directory cannot be created, caching is disabled without preventing launch. Guest libraries use `BOX64_LD_LIBRARY_PATH`; they never enter Perlin's native loader path. `singleplayer/guest-libs` can supply an additional or replacement x86-64 dependency. Box64's output and BDS's stdout/stderr are forwarded to `perlin.log` with a `[bds]` prefix. On Windows the child is created without a console window. The Perlin log identifies the selected runtime. A missing or wrong-architecture packaged runtime produces an explicit diagnostic. If the packaged executable is absent, an existing compatible `singleplayer/box64` or absolute PATH entry remains available as a developer fallback.

## Native source builds

The private Box64 target is enabled by default on native glibc ARM64, RISC-V 64 and LoongArch64 Linux builds. It does not build on Windows, x86-64 Linux, macOS, Android, BSD, iOS, Xbox or web. It uses a separate native GCC/ASM CMake build, Python 3, Make and Git, independent of Perlin's C++ flags. CPM caches the pinned Box64 source; the parent compiler cache launcher is forwarded. The build job supplies the guest GCC libraries using distribution cross packages.

On a Debian/Ubuntu target with the cross packages available:

```sh
sudo apt-get install gcc make python3 git binutils libstdc++6-amd64-cross libgcc-s1-amd64-cross
sh tools/ci/stage_box64_guest.sh "$PWD/box64-guest"
cmake -S . -B build -G Ninja -DPERLIN_BOX64_GUEST_DIR="$PWD/box64-guest"
cmake --build build --parallel
cmake --install build --prefix dist
```

`PERLIN_BOX64_SOURCE_DIR` can use a local upstream checkout instead of fetching it (use a fresh build directory after changing the checkout). `PERLIN_BOX64_TAG` pins the upstream release; `PERLIN_BOX64_JOBS` controls its independent compiler parallelism. `-DPERLIN_BUNDLE_BOX64=OFF` omits the private translator. Other distributions may supply a staged directory with `guest-libs/libstdc++.so.6`, `guest-libs/libgcc_s.so.1` and `licenses/guest-packages.txt` plus the corresponding license texts. When no guest directory is provided, only the translator is built and the host/user must provide any missing guest libraries. This keeps the source tree free of vendored third-party binaries. Guest libraries have their own licenses; release maintainers must ensure the exact corresponding source remains available and satisfy any redistribution requirements. The staging script preserves the installed packages' copyright files, versions and source distribution metadata.

## Validation and limits

- `tests/bds_runtime_selftest.cpp`: runtime resolution, CPU/ELF checks, guest path construction and missing/corrupt runtime handling.
- `tests/box64_build_selftest.py`: offline CMake configure/build/install fixture and unsupported-platform exclusions. It uses a synthetic executable, not a CPU emulator.
- `tools/ci/smoke_box64.sh`: Linux ARM64 CI compiles and runs a real x86-64 C++ guest using the installed Box64, exercising threading, exception unwinding and repeated launches. The job also verifies the AppImage contents. A successful smoke test is not an end-to-end BDS compatibility test.

Official Linux ARM64 builds remain experimental until the CI job and real BDS startup, world creation, save/reopen and shutdown have passed on ARM64 hardware. RISC-V and LoongArch have source-build rules only; Perlin's full client builds and BDS compatibility on those targets are not established. macOS requires an additional Linux VM/compatibility environment, Android needs a Linux userspace rather than Bionic, and BSD/console/iOS/web have their own OS or execution constraints. None of those platforms gain BDS support from this change. Use Perlite there.

## Automatic BDS installation

- The release descriptor in `BdsInstallPolicy.hpp` pins official BDS **1.26.66.1** for client network protocol **2225**. Mojang's protocol changelog confirms 1.26.60 through 1.26.66 use protocol 2225. Download URLs come from `https://net-secondary.web.minecraft-services.net/api/v1.0/download/links`; SHA-256 pins were obtained from `https://raw.githubusercontent.com/EndstoneMC/bedrock-server-data/v2/release/1.26.66/metadata.json` (Linux also matches the AUR package). These are independent recorded hashes, not Mojang-signed hashes. The client never fetches a mutable third-party manifest at runtime.
- The world-creation and world-list UI shows an inline notice before Create/Play. Consent is recorded locally in Perlin's options when the user chooses to start a BDS world; canceling does not download or create a world. Headless operation requires prior interactive BDS consent. BDS does not use Java's `eula.txt`.
- `singleplayer/.bds-cache/<platform>-<version>.zip` is a verified, shared local archive. Partial downloads are discarded. Extraction streams to a temporary staging folder with size, count, duplicate path and unsafe-entry checks. The installer validates the binary architecture and restores Linux executable permissions. The startup screen shows preparation, download, verification, extraction, installation and server startup. Leaving during preparation requests cancellation.
- The runtime lock is held through child shutdown. World saves remain in `singleplayer/worlds`; the installer excludes this tree, keys, backups, logs and private runtime directories. The archive installer protects existing allowlists and permissions, but the managed singleplayer launcher intentionally rewrites `allowlist.json` and `permissions.json` for the signed-in account before every launch. Perlin manages `server.properties`, restricts the server to one authenticated player and grants only that player operator. Keep a separate BDS installation for public servers or custom ACLs. The installer updates archive-owned files in the working directory, leaves unrelated custom packs untouched, and removes obsolete stock files only when their old SHA-256 still matches. If migrating a manual BDS installation, stock files with matching names are replaced; back up custom edits to those files. The verified archive and interrupted-install marker support repair/retry, not a fully atomic directory swap. A managed install's high-water version prevents automatic downgrade. Back up worlds before upgrades; manually installed older/newer worlds have no recorded managed version.
- On a compatible subsequent launch, Perlin checks the installed manifest, file sizes and binary hash and reuses the installation without network access to the BDS CDN. Missing or damaged tracked files (including same-size binary corruption) trigger repair from the cached archive. Same-size corruption of non-executable files is not checked on every launch. Microsoft sign-in still requires connectivity as applicable. Delete the installed manifest to force repair. Cached archives for prior versions are retained locally; remove unused ZIPs manually to reclaim space.
- When updating `kBedrockProtocol`, update both pinned release entries and their hashes in `BdsInstallPolicy.hpp`; the protocol static assertion deliberately prevents a client from silently downloading an incompatible release. When publishing a compatible patch release with a new BDS pin, Perlin automatically installs the new archive the next time a BDS world opens. It never blindly installs the latest upstream version.
- `bds_install_policy_selftest` exercises pinned versions, protocol and path restrictions. `bds_installer_selftest` uses a synthetic ZIP with the actual miniz reader and local filesystem, tests cache reuse/repair, cancellation, hashes, upgrades, protected saves and locks; it never downloads proprietary binaries. The core-only test mode (`-DPERLIN_BDS_CORE_ONLY`) tests the filesystem/metadata path without miniz. A complete CI and real BDS startup on Windows/Linux/ARM64 remain required.

## World creation integration

- Creative selects cheats by default; the player mode reported as protocol `5` inherits the server world mode, including subsequent changes.
- More exposes game rules, known experimental flags and validated server properties. Properties are saved beside each world in `.perlin-bds-properties`. The network, owner and inbound debugging configuration is controlled by Perlin.
- Selected rules and experiments that cannot be represented in `server.properties` are recorded in `.perlin-bds-pending-options`. On a new world the managed server generates a canonical save, shuts down, and Perlin applies the selected NBT options, then restarts the server before the first player joins. `.perlin-bds-level-before-options.dat` preserves the original file. Pending work is recoverable on the next launch. Spawn terrain generated during the initial server boot is not regenerated; experiment behavior and the exposed flags depend on the server version.
- `bds_world_settings_selftest` covers property validation, ACL serialization, pending option recovery, and NBT preservation using a synthetic save. Title-controller and packet-handler tests cover creation selections and default-mode resolution. Real BDS joins and the Windows child-process path still require end-to-end validation.
