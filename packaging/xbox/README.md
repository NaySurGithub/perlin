# Xbox UWP build

The `xbox` job in the Build workflow builds the normal Perlin game target for x64 WindowsStore,
not the previous probe. On a Windows development machine with the UWP C++ tools,
Windows SDK, Ninja, Python, Git and vcpkg installed, run:

```powershell
.\packaging\xbox\Build-Uwp.ps1 -PackageVersion 1.0.0.1
```

The Xbox build requires the updated perlin-api revision-5 host dispatch fix
(`sdk/perlin/host.hpp`). Update that repository before building Perlin. The
package script compiles the SDK's dispatch regression with the WindowsStore
compiler before compiling the game. For an unpublished local SDK checkout,
pass `-ApiDir C:\path\to\perlin-api`.

Use Xbox Dev Mode and Device Portal for development deployment. See
[the full build, signing and deployment notes](../../docs/xbox-dev-mode.md).
The full Windows build and Xbox runtime remain unverified.

## Maintaining an SDL UWP fork

The default build fetches `XboxEmulationHub/SDL3-uwp` at `release-uwp-3.4.18`
and applies checked WinRT input corrections. To maintain these changes as
ordinary commits, fork that repository and check out the same release tag.
From the Perlin source directory:

```powershell
cmake -DSDL_SOURCE=C:/src/SDL3-uwp -P tools/uwp/patch_sdl.cmake
```

Review and commit the four modified files in the SDL checkout, push the
branch, and pin its commit (prefer the full 40-character SHA):

```powershell
.\packaging\xbox\Build-Uwp.ps1 -SdlRepo theperlinproject/SDL3-uwp -SdlRef YOUR_COMMIT_SHA -SdlPatchesInFork
```

For GitHub Actions, use repository variables `PERLIN_UWP_SDL_REPOSITORY`,
`PERLIN_UWP_SDL_REF`, and `PERLIN_UWP_SDL_PATCHES_IN_FORK=true`. The third
variable should only be enabled when the selected fork actually contains the
corrections. Unset all three to use the default upstream release. Normal
Windows/Android/BSD builds still use upstream desktop SDL, not this fork.

The Xbox renderer defaults to SDR output and one frame in flight. This bounds
render queuing but can reduce throughput compared with multiple frames in
flight; measure frame time and input latency on a console. The framebuffer
extent, capture transitions, and initial presentation policy are logged.

Recommended console checks: move the mouse continuously through more than a
full turn, hold W while moving, click left/right simultaneously, scroll,
open/close the pause menu, enter text in chat, switch controller and mouse,
press Xbox Guide then resume, and compare screenshot colors and UI at each
supported display resolution. Source tests do not certify Xbox timing or
pixel parity; a WindowsStore build and actual console testing are required.
