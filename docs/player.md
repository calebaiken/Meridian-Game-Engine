# Meridian Player

Use **File > Portable project…** in the editor to export the current scene. Choose a new name and an existing parent folder, select a playback mode and press **Create folder**. The [workbench guide](workbench.md#portable-projects) explains what happens to unsaved edits. Open `MeridianPlayer.exe` in the exported folder. You can move that whole folder to another Windows x64 machine with Direct3D 11 and the needed Windows media codecs.

The player contains the native renderer, simulation and media playback. It has no editor panels, grid, camera controls or asset authoring tools. The standalone executable in the editor installation expects a scene argument. An exported project supplies its own `main.meridian`, `playback.txt` and [referenced files](package.md).

## Choose what the clock drives

| Mode | Motion | End |
| --- | --- | --- |
| Simulation | Start from the scene as authored. Advance bodies and fields at the fixed physics rate. Ignore object and camera keys. | Runs until stopped. |
| Sequence | Sample the recorded camera and object keys, including cuts. Leave physics off. | Hold the last pose at the scene duration. |

Both modes use the scene clock for sprites, model animation and timed audio. A pause, seek, restart or focus change stops the current audio stream. The player starts the mix again at the new playback time when you resume. After repeated stalls the player waits for one stable second before retrying sound. The title bar reports missing audio playback. Turn on **Mute** to inspect motion in silence. Machine speed, audio hardware and device latency can affect synchronization.

## Window controls

In simulation, [bindings](actions.md) take priority over Space, R, M and the Right arrow. The title bar switches to the corresponding function key. The function keys always remain available. The first connected XInput controller supplies digital buttons. Held buttons are ignored on connection until released. Losing focus cancels input silently. A paused simulation can receive fresh input for a manual step. A sequence ignores scene actions.

| Key | Effect |
| --- | --- |
| F6 or Space | Pause, resume or replay a finished sequence |
| F9 or R | Restart at zero and run |
| F8 or M | Mute or restore the scene mix |
| F7 or Right | Advance a paused simulation by one tick |
| Left / Right | Seek five seconds in a sequence |
| F11 | Toggle borderless full screen |
| Escape | Return to a window, or close a windowed player |

Leaving the player pauses playback. Focus alone does not resume it. Interactive simulation limits catch-up after a stall. Use an exact tick count for reproducible measurements. See [playback clocks and budgets](playback.md) for the runtime API.

## Launch from a tool

The following PowerShell commands assume you are in the installed folder. Supply a direct scene file or omit it to read an exported folder. Explicit scene files default to simulation. An explicit mode overrides the project setting.

```powershell
.\MeridianPlayer.exe C:\Work\camera.meridian --mode sequence --time 1.25 --paused
.\MeridianPlayer.exe C:\Work\camera.meridian --view topDown --ticks 0 --snapshot C:\Work\overhead.png
.\MeridianPlayer.exe C:\Work\physics.meridian --ticks 120 --width 960 --height 540 --mute
.\MeridianPlayer.exe C:\Work\physics.meridian --ticks 120 --snapshot C:\Work\tick120.png --warp
```

- Use `--ticks` for 0 through 1,000,000 simulation ticks or `--time` for a sequence position in seconds up to its duration. A restart always returns to zero.
- Omit `--view` for the saved camera. Use `--view isometric` in 2.5D or 3D and `--view topDown` in 3D for [orthographic framing](cameras.md). Use `--view free` to follow the stored orbit. A launch override applies for the entire run, including camera keys. The original project stays unchanged.
- For a reproducible simulation snapshot, add `--input changes.json` to `--ticks N --snapshot NEW.png`. The [trace](input-trace.md) lists ordered changes to named actions. This mode does not poll physical hardware.
- The requested size defaults to 1280 × 720. Each dimension may be 1 through 8192 with at most 16,777,216 pixels combined. Use `--fullscreen` for interactive presentation. Hardware is preferred with software fallback. Pass `--warp` to select the Windows software rasterizer.
- A snapshot writes a new PNG with no window, sound or editor overlays. An existing file, a render warning or an incompatible option such as `--paused` or `--fullscreen` fails the request. Wait for the process to exit and check its status before reading the frame. A GUI executable can return control to an interactive shell before the process exits.
- Use `--help` to print the player options. For [machine-readable creation, validation and packaging](automation.md), use the companion `meridian-cli.exe`. The player and CLI work offline.

The exported files remain editable. This build supplies a single-scene player with fixed native behavior. It has no embedded scripting language, multi-scene launcher, installer or asset encryption. Keep source projects and their media separately.
