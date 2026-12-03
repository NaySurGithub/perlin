# Xbox UWP build

The `xbox` job in the Build workflow builds the normal Perlin game target for x64 WindowsStore,
not the previous probe. On a Windows development machine with the UWP C++ tools,
Windows SDK, Ninja, Python, Git and vcpkg installed, run:

```powershell
.\packaging\xbox\Build-Uwp.ps1 -PackageVersion 1.0.0.1
```

Use Xbox Dev Mode and Device Portal for development deployment. See
[the full build, signing and deployment notes](../../docs/xbox-dev-mode.md).
The full Windows build and Xbox runtime remain unverified.
