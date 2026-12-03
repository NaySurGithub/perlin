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

Download the official **Linux x86-64** Bedrock Dedicated Server archive from the BDS download button, accept its terms and extract into the folder opened by **Open BDS Folder**. Sign in with a Microsoft account. BDS is not redistributed and automatic downloading is not part of this change. On Windows use the official Windows BDS archive. The ARM64 runtime still depends on a compatible native glibc userspace and host libraries such as libcurl, OpenSSL and zlib; the Debian package declares these dependencies. The AppImage does not bundle a complete Linux OS. Box64 compatibility can vary by BDS release, CPU and OS page size.

The ARM64 runtime uses Box64's dynamic recompiler with a conservative strong-memory setting (`BOX64_DYNAREC_STRONGMEM=2`) for the server's multithreaded workload. It enables DynaCache in `singleplayer/.box64-cache` with a 512 MiB target limit. If the cache directory cannot be created, caching is disabled without preventing launch. Guest libraries use `BOX64_LD_LIBRARY_PATH`; they never enter Perlin's native loader path. `singleplayer/guest-libs` can supply an additional or replacement x86-64 dependency. Box64's output and BDS's output go to `singleplayer/bds.log`; the Perlin log identifies the selected runtime. A missing or wrong-architecture packaged runtime produces an explicit diagnostic. If the packaged executable is absent, an existing compatible `singleplayer/box64` or absolute PATH entry remains available as a developer fallback.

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
