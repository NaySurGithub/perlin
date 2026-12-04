# Experimental native OpenBSD and NetBSD ports

These are initial native amd64 build targets, not Linux binaries or Linux emulation.
The first target releases are OpenBSD 7.9 and NetBSD 10.2. The native builds,
window creation, rendering, networking, audio, worlds, controller input and mods
still need verification on those systems. The usual desktop x86-64-v2 release
CPU baseline applies. Neither BSD build is a required release job while the
ports are experimental.

## Packages and operation

- `Perlin-openbsd-x64.zip` is produced by `openbsd-x64`.
- `Perlin-netbsd-x64.zip` is produced by `netbsd-x64`.
- Use the archive matching your OS and release (`BSD-BUILD.txt` inside the archive
  records the build machine's release). Do not substitute the FreeBSD or Linux ZIP.
- Install an X11 desktop and native graphics/audio drivers. Vulkan and OpenGL ES
  3/EGL are compiled in; either requires a working native driver and display.
  No Vulkan compatibility layer or software renderer is bundled. X11 is the
  initial window system; native Wayland support is not part of these ports.
- OpenBSD uses its base C++ runtime and X11 libraries, plus installed `libxkbcommon`
  and `xdg-utils` for desktop integration. NetBSD uses the pkgsrc GCC 14 runtime
  (`gcc14`, installed under `/usr/pkg/gcc14`), X11, `libxkbcommon`, `xdg-utils` and
  a current CA certificate bundle (`mozilla-rootcerts-openssl`). Install other
  native shared libraries if required by your platform's graphics stack; inspect
  `ldd ./Perlin` for unresolved dependencies. GPU support varies by OS and card.
- Extract the package and run `./Perlin` in a graphical session. No root account
  is needed to run the game. Data follows the existing XDG data path policy.
- Update by manually extracting a newer archive for the same BSD release. The
  in-game executable replacement updater is intentionally disabled for these
  ports; it must not replace a working native binary with a Linux or other BSD
  release asset.

## Build

The GitHub workflow builds the SPIR-V shader pack on Linux. Both BSD VMs receive
that exact pack, since a native Slang compiler is not bundled. For a native build,
install the tools listed in the workflow, obtain a matching `perlin_shaders.pack`
from the same source revision, and run from the Perlin source root:

```sh
sh tools/ci/build_bsd.sh openbsd /absolute/path/to/perlin_shaders.pack
# Or on NetBSD:
sh tools/ci/build_bsd.sh netbsd /absolute/path/to/perlin_shaders.pack
```

The script uses a native C++23 toolchain and builds the existing pinned OpenSSL
release separately from the OS SSL library. OpenBSD's base LibreSSL is not a
substitute for the required OpenSSL APIs. OpenSSL headers and static libraries
must match; configure rejects incompatible versions. The script checks SDL's
actual X11 configuration, builds the game and tests the installed executable
before packaging. The NetBSD job takes its GCC runtime paths from the selected
compiler and performs an early native C++ runtime probe. If the installed
executable fails, the smoke runner prints and preserves its direct output, exit
status, ELF metadata and loader diagnostics, and checks immediate symbol binding
and explicit runtime paths without treating diagnostic retries as a pass.
The NetBSD VM copies the diagnostic logs back before propagating the failure.
Builds depend on the existing Perlin API, Perlite and Conduit
repositories and the usual CPM downloads. No dependency source is included in
this source archive.

The WASM engine is wasm3, with explicit memory bounds checks and native thread
stack detection. OpenBSD uses `pthread_stackseg_np`; NetBSD uses
`pthread_getattr_np`. A 256 KiB native interpreter stack budget is further bounded
by available stack space. Older GCC on NetBSD uses the checked dispatch fallback;
very long unoptimized instruction chains may trap at that budget rather than
exhaust the thread stack. No JIT or changes to BSD memory protections are required.

## Verification status

Dependency-free configuration cases, Unix executable path fixtures and real wasm3
interpreter tests were run on Linux. Native BSD header compilation, actual stack
APIs, a full game build and installed-executable smoke tests are part of the new
VM jobs. They have not yet been run here. A successful VM build is necessary but
not sufficient to establish gameplay and GPU compatibility on actual hardware.
