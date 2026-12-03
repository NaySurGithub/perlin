# Native game performance policy

This source update extends the preceding Form Exit and CubeCraft optimization bundle. It does not require a Conduit source change.

## Configuration

`PERLIN_GAME_PERFORMANCE` is read once at launch:

- `auto` (default): on Windows, request Above Normal process scheduling and HighQoS while the game is focused, and raise the SDL input and render threads to Above Normal relative thread priority where appropriate. Existing higher priorities are retained. Background worker pools keep their existing lower relative priorities. Linux/Android critical threads request nice -4 if the OS permits; Apple critical threads request user-interactive QoS.
- `high`: opt-in Windows High process priority while focused. This can hurt responsiveness on a heavily loaded machine and may decrease FPS; compare it against `auto`. On other platforms it uses the same thread policy as `auto`.
- `off` (or `0`): no application scheduler/QoS adjustments or high-resolution frame timer. Game metadata and the executable's hybrid-GPU exports still apply, as these are independent from the runtime scheduling policy.

The policy releases its requested scheduling changes when focus is lost, the window is minimized, or the game exits. Hidden launches do not receive a foreground boost. The render thread observes focus changes on its next frame. Existing process priority and power throttling settings are captured before a change and restored on departure, subject to OS API success. Linux nice changes are best effort and may be rejected for ordinary accounts; this is not a reason to launch the game as administrator or root.

Windows HighQoS explicitly disables execution-speed power throttling using the documented ProcessPowerThrottling API. API availability and failures are handled without failing launch. This does not disable battery or thermal protections, change system power plans, enable Windows Game Mode, reserve a fixed CPU/GPU share, pin every thread to a core, use real-time priority, or allocate arbitrary RAM/VRAM. Existing VSync, FPS limits, background caps and rendering quality settings are unchanged.

NVIDIA Optimus and AMD PowerXpress high-performance preferences are exported from the executable. These are hints for supported hybrid graphics drivers; the actual device remains subject to the OS/user preferences and Conduit's adapter selection. A system with only an Intel integrated GPU cannot switch to a nonexistent discrete GPU. SDL's application metadata now identifies Perlin as a game. Android already declares the game category and requests the fastest same-resolution display mode; these existing settings are preserved.

A per-thread high-resolution Windows waitable timer improves capped-frame pacing without spinning through the entire final wait or changing the global timer resolution. Unsupported systems retain the existing pacing fallback. The Windows frame statistics now use GetThreadTimes for actual render thread CPU time.

## Benchmarking on Windows

From the same Developer PowerShell and directory as the executable, compare the same world/location, same renderer, same graphics settings, same FPS limit and same VSync setting. Allow assets to finish loading before comparing.

```powershell
$env:PERLIN_PROFILE = '1'
$env:PERLIN_FRAME_STATS = '5'
$env:PERLIN_GAME_PERFORMANCE = 'auto'
.\Perlin.exe
# Exit, then repeat with 'high' and 'off' if useful.
```

Check the `[performance]` and `[framestats]` lines in perlin.log. Compare average FPS and p95/p99 frame duration, not only peak FPS. Lower tail frame times are better. Use Windows Settings > System > Display > Graphics to choose High performance for Perlin.exe if there is a suitable second GPU. The native exports do not override a user's GPU choice.

To verify the exports from a Visual Studio developer terminal:

```powershell
dumpbin /exports Perlin.exe | findstr /I "NvOptimusEnablement AmdPowerXpressRequestHighPerformance"
```

## Verification

The standalone `game_performance_selftest` (auto, high, off) and existing `framegen_pacer_selftest` were compiled and run on Linux. Tests exercise mode parsing, repeated focus events, publication to the render thread, focus loss, reactivation, shutdown and CPU-time monotonicity. Linux nice boosts were denied with EACCES in the test sandbox and fell back correctly. The Windows-specific assertions (priority restoration and high-resolution wait when available) are included for running the test natively. The full Windows client, actual Win32 API effects, macOS/Android builds, and gameplay FPS have not been verified in this environment.

## References

- Microsoft Win32: https://learn.microsoft.com/en-us/windows/win32/procthread/scheduling-priorities
- Microsoft Win32: https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-setprocessinformation
- Microsoft Win32: https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw
- Microsoft Win32: https://learn.microsoft.com/en-us/windows/win32/procthread/quality-of-service
- SDL game metadata: https://wiki.libsdl.org/SDL3/SDL_SetAppMetadataProperty
- AMD GPUOpen: https://gpuopen.com/learn/amdpowerxpressrequesthighperformance/
- NVIDIA Optimus: https://developer.download.nvidia.com/devzone/devcenter/gamegraphics/files/OptimusRenderingPolicies.pdf

### Reliable profiling launch

Run the updated game directly, for example in Windows CMD from the folder containing Perlin.exe:

```cmd
start "" /wait "%CD%\Perlin.exe" --profile --frame-stats 5
```

`--profile` enables normal CPU/GPU work timing and five-second paced frame statistics without requiring environment flags. `--frame-stats <seconds>` optionally changes the interval (1 to 300 seconds), or enables only frame statistics when used by itself. `--profile-views` requests detailed GPU view timing and may disable optimizations; do not use it for representative FPS comparisons. The last explicit mode flag wins. `--profile` selects normal profiling even if `PERLIN_PROFILE_VIEWS` was inherited.

The log must begin with `[diagnostics] profile_config=v2 profile=true frame_stats=5 profile_views=false source=normal-cli` followed by environment presence information. The renderer also logs effective VSync, FPS limits, and frame generation. `[profile]` measures frame work before pacing; `[framestats]` measures frame intervals, including pacing. Profiling remains off by default. The legacy environment variables still work; Windows desktop reads both the native and CRT environments. An invalid environment interval falls back to five seconds, and an invalid explicit interval is rejected.

If the startup line is absent, check that the launched executable is the newly compiled version and that you are reading the latest `%APPDATA%\Perlin\perlin.log`. The prior launch log is saved as `perlin.prev.log`. Avoid launching the game from Explorer after setting variables in a different CMD window.
