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
