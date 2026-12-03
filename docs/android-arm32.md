# Android ARM32 (initial support)

Build uses the same Android application and CMake source as ARM64. GitHub Actions
runs `android-arm64` and `android-arm32` independently in the Build workflow.
The release job waits for both jobs, as for other required platform builds.

| | ARM64 | ARM32 |
|---|---|---|
| Android ABI | arm64-v8a | armeabi-v7a |
| APK | Perlin.apk | Perlin-android-arm32.apk |
| Minimum SDK | 26 (Android 8.0) | 26 (Android 8.0) |
| Renderer | Vulkan or OpenGL ES | OpenGL ES 3+ |
| Plugin runtime | WasmEdge | wasm3 |
| OpenSSL target | android-arm64 | android-arm |

Install the APK matching the device's supported ABIs. Both APKs have the same
application ID. They are not two independently installed applications. Updates
require the same signing key and use the ABI-specific release filename.

Local Gradle builds use `-Pabis=armeabi-v7a` or `-Pabis=arm64-v8a` (the default).
Build one ABI per APK. Supply the existing SDL checkout and OpenSSL base directory
with the corresponding ABI's install in its own subdirectory, as the workflow does.

## ARM32 limitations

- The currently integrated Conduit Vulkan implementation has pointer-sized
  assumptions for native resource handles. Vulkan's non-dispatchable handles
  have a 64-bit representation on 32-bit targets. ARM32 uses GLES until that
  backend is ported and validated. Vulkan remains optional in the manifest.
- The ARM32 tuning profile limits requested render distance to 16 chunks,
  reduces worker counts and mesh-cache allocation, and uses at most two GPU
  frames in flight. The two-GiB tuning budget is not a hard cap on all allocations.
  The WASM runtime caps each linear memory to 256 MiB and uses a smaller native
  call-stack budget. Large packs and multiple plugins may still exhaust address
  space. These conservative initial defaults do not apply to ARM64.
- Singleplayer (embedded Perlite), touch/controller input, RakNet/NetherNet and
  normal plugin loading remain enabled. This is not a guarantee that every mod,
  shader pack or older device will work.
- Android HTTP downloads now report progress through JNI to native atomics,
  avoiding non-atomic Java writes into C++ atomic objects on either ABI.

## Validation

CI runs ABI configuration/negative APK fixtures, the worker and atomic regression,
and the desktop-JVM integration test of the actual JNI bridge. The NDK compiler
syntax-checks the architecture-specific headers before the full Gradle build.
Each produced APK is checked for correct ELF class, CPU machine, required files,
absence of mixed ABIs, archive integrity and Android signing.

On a real device check `perlin.log` for:

```
[android] abi=armeabi-v7a pointer_bits=32 wasm_runtime=wasm3
```

The renderer should report OpenGL ES. Test login, asset download/cancellation,
world creation and reload, multiplayer, plugin load, touch/controller input,
resume and sustained memory use. These full-device tests and the first Android
NDK build are still pending; this source update does not include a compiled APK.
