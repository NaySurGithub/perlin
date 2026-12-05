# Perlin replays

* **Record**: pause menu -> *Start Replay* / *Stop Replay* (side by side; the inactive one is locked). Recording can start mid-game: the world, entities and players are reconstructed from a state cache. Files go to `<data dir>/replays/*.perlinreplay` (a zip: `metadata.json`, `chunk_N.bin`, optional `thumbnail.png`, `editor.json`). Drop a `.perlinreplay` on the window to import it.
* **Play**: title screen -> *Replays*. Opens Replay Studio directly. See the workspace section below for controls.
* **Keyframes** (Studio -> Keys): camera path (position, rotation, roll, FOV), playback speed (timelapse/slow motion), time of day (with freeze). Smooth, linear, hold and ease interpolation. Stored in `editor.json` inside the replay.
* **Export** (Studio -> Export): any resolution up to 16384, any frame rate (e.g. `23.976`, `30000/1001`, `144`), 1-4x supersampling, range (whole / in-out / custom), hide GUI, file name template, output folder, screenshot, queue. Video goes through ffmpeg (`<data dir>/ffmpeg/ffmpeg(.exe)` or PATH; Windows can download it from the Advanced tab). Formats: MP4, MKV, WebM, MOV, AVI, MXF, TS, FLV, OGV, GIF, WebP, APNG and PNG/JPEG/BMP/TIFF/EXR/WebP sequences, plus *Custom* where any ffmpeg encoder/muxer/extension/extra arguments can be typed in. PNG sequences work without ffmpeg.

## FFmpeg and platform encoders

Desktop Windows x64 bundles a pinned standalone FFmpeg executable. Other native Unix targets can build and cache a small pinned FFmpeg SDK and executable. Android, iOS, Web and Xbox/WindowsStore use in-process libraries, because launching a desktop executable is not supported on those platforms. Windows ARM64 uses its native vcpkg SDK. The build script pins FFmpeg 7.1.6 for the source-built targets, and its cache key includes the target ABI, SDK, compiler and configuration. End users do not compile FFmpeg.

Xbox uses a minimal WindowsStore software encoder build. Hardware Media Foundation and desktop capture APIs are not enabled in this SDK; H.264 hardware encoding availability varies by platform. Android MediaCodec and Apple VideoToolbox are enabled in their respective recipes. The export dialog reports actual encoder/muxer availability. If an encoder cannot be initialized, choose another supported encoder or format; requesting an unavailable format does not silently change it to AVI. PNG sequences and explicitly selected legacy AVI work without FFmpeg.

## Smooth rewinding, skins and server packs

- **Rewinding never rebuilds terrain.** While a replay plays, the world keeps a per-second undo log (up to 768 MB). Seeking backwards rolls the loaded chunks back to that second and keeps every chunk already meshed; chunks that only exist later in the replay are simply kept. Only if the undo log no longer reaches that far (very long replays) or the dimension changed does Perlin fall back to rebuilding the world from the nearest snapshot.
- **Seeking forwards** just applies the packets in between faster; there is no restart.
- **Recorded player**: drawn standing on the ground (recorded positions are eye height) with movement and rotation interpolated between samples, wearing the skin from their PlayerList entry (updated by skin-change packets).
- **Server resource packs** in use when recording are stored inside the `.perlinreplay` (`packs/` + `packs.json`, including the pack content key) and are mounted when the replay opens, so it looks the same on any computer. Replays recorded before this change have no stored packs.
- **Mouse**: stays free in the replay; hold the right button or press Tab to capture it, Esc/Tab to release.

## Export speed and progress

- Frames are captured without waiting: the renderer keeps drawing the next frame while finished frames are scaled and encoded on a separate thread (memory is capped, so a slow encoder just throttles the renderer).
- VSync is switched off while exporting, and only the first frame waits for the world to be fully drawn; later frames wait one step.
- The default x264/x265 preset is now `veryfast` (change it under Advanced > Encoder preset).
- Progress is shown in its own small window ("Frame 12/300", a progress bar, percent, speed, time left, and a Cancel button; Esc also cancels) and in the main window's title. Nothing is drawn into the frames being captured, so there is no flicker and nothing can leak into the video. Platforms without that window fall back to an on-screen panel.
- Replay camera: WASD/Space/Shift fly with smooth acceleration, arrow keys turn, scroll changes speed, hold the right mouse button (or press Tab) to look with the mouse. The game HUD and HUD mods are hidden during replays.

## Replay Studio workspace

Opening a replay takes you directly into Studio, paused at the beginning. New projects open the **Start** inspector with a short guide; existing projects open **Keys**. Drag the top edge of the timeline or the left edge of the inspector to resize the docks. **Panel** hides the inspector. **Preview** (P/Esc) hides the editor; P/Esc restores it. The Fit viewport displays the complete camera frame on supported GPU backends; Fill crops the existing full-window render. The editor uses its own DPI-aware scale, separate from gameplay GUI scale.

- Start by clicking the timeline ruler, holding RMB in the viewport to fly with WASD/Space/Shift, then releasing RMB and pressing K or **+ Key**. Move to a later time, create another pose and choose **Play camera path**. Export uses camera keys when present. Tab toggles mouse capture.
- **Keys** edits camera position, easing, FOV and roll; **Scene** controls HUD, entities, players, nametags, fog, weather and daylight. Speed and daylight tracks appear automatically when used, or select **Tracks** to show all tracks.
- Drag a key or clip to retime it; drag clip edges to trim it. Shift disables snapping. Wheel zooms the timeline, Shift+wheel pans, F/Fit shows the full timeline. Space plays/pauses, J/L seek five seconds, I/O define the export range, M adds a marker, Delete removes a selected key or clip.
- **Media** imports images, video and audio through a file picker on supported platforms or by dropping a file. Select a clip to change its position, size, trim or volume, split/duplicate/remove it, or change its stacking order. Media is composited at export, not yet in the live preview. Keep the replay's adjacent `.media` folder with the project.
- **Save** (Ctrl+S) persists the timeline, scene and export range. Undo/Redo (Ctrl+Z, Ctrl+Shift+Z or Ctrl+Y) cover timeline and scene edits, not recording metadata/markers. Export and Library save before leaving. The asterisk indicates unsaved work. Export defaults to In/Out when a range is set.

## Client-side actions (swings, mining, hotbar)

Besides the player's position, recordings now store the serverbound packets that show what the player *did*: arm swings (Animate), block actions inside PlayerAuthInput and PlayerAction (start / crack / continue / predict / stop / abort) and hotbar changes (MobEquipment). During playback they are decoded and acted out: the first-person hand swings, break cracks grow on the block being mined, hit particles and hit/break sounds play, and the selected hotbar slot follows the recording. Older replays only contain the position packets, so they show none of this. Seeking discards these events until the target time is reached.

Limits: mining speed is recomputed from the held item (haste, enchantments and effects are not known), and place/use animations rely on the recorded swing packets.

## Offscreen export

While exporting, the game is rendered into an offscreen target (the frame-generation target is reused) and that target is what gets captured. The window shows a copy of it with the progress panel drawn on top in its own last view, so the panel stays on screen the whole time and never appears in the video. Set `PERLIN_EXPORT_DIRECT=1` to go back to capturing the window directly (the panel then hides on captured frames).
