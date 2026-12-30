# Standalone player and project relocation

**First 0.4 candidate.** The [Windows PowerShell test](../tests/player.ps1) passed 118 checks across 25 launches on 2026-12-30. All five WARP snapshots matched their CLI references and pixel probes. The simulation package occupied 1,208,547 bytes and the sequence package 1,208,545 bytes. Each contained 1,299 asset bytes. This run used a player with SHA-256 `395532C6AEF96FB9A728270CD84E9B42142AC0C93783CB27E65A09CAE4B41983` and predates the audio recovery changes.

Use a trusted local Release build or installation with `Meridian.exe`, `meridian-cli.exe` and `MeridianPlayer.exe` together. The adjacent `licenses` directory must contain `cgltf-LICENSE.txt` and `json-LICENSE.txt`.

```powershell
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File tests/player.ps1 -Cli build/out/Release/meridian-cli.exe
```

The test records SHA-256 hashes for all three executables. A full run makes 25 process calls, each with a 20-second exit deadline. Every player call requires `--snapshot` and a match against the trusted player hash. The test creates its own temporary folder with spaces and non-ASCII characters and removes it after verifying the directory tree.

## Project integrity

The fixture has two different PNGs named `tile.png`, a two-pixel Radiance sky and a short silent PCM track. Nine references span sprites, a disabled entity, four material maps, the sky and audio. The disabled sprite uses a hard link on NTFS and a second relative spelling of the same path elsewhere.

The `playback` object in the CLI schema must identify the player, both modes, the default and the corresponding start and snapshot flags. The default export must select simulation. The other export requests sequence explicitly.

For both packages, the test checks the reported destination and mode, compares the four asset hashes against each path in the saved document and reconciles the reported byte counts with the nine exported files. It compares both licenses and the player executable with the trusted originals. Then it moves both package directories, deletes the generated source project and launches the copies from an unrelated working directory.

## Playback checks

The player renders 128 × 64 PNGs on WARP. Each image must match a CLI render made before relocation, byte for byte. The CLI and player share a renderer, so two pixel probes also check the expected result without relying on either program to choose the right pose.

| Mode | Sample | Moving sprite | Blue sprite |
| --- | --- | --- | --- |
| Simulation | One tick at 4 Hz | Red at (64, 32) | (96, 32) |
| Sequence | 0.289999999 s | Red at (32, 32) | (96, 19) |
| Sequence | 0.29 s | Green at (32, 32) | (96, 19) |

The moving sprite starts at x = −5 m and travels at 20 m/s. One simulation tick brings it to the center. Sequence playback leaves its position alone and applies the blue sprite's authored cut at 0.28 s. The first sprite cell lasts 29 ticks at 100 Hz. Both sequence times round to the same single-precision number, so the color change checks the clock through parsing, sampling and rendering.

The same sequence frame is tested from an explicit scene and from the relocated default scene. Overriding a sequence package with `--mode simulation` must reproduce the simulation result.

## Player controls

The [native transport test](../tests/qa-transport.cpp) calls the [controls used by the window](../player/transport.hpp) directly. Focus loss must pause playback, discard held actions and queued taps, and preserve a partially elapsed tick. A manual step keeps the simulation paused. Restart clears that fraction. The sequence checks six 24 Hz frames, five-second seeks, mute and replay from both a paused seek to the end and a natural finish.

At 64 Hz, a stall lasting 9½ ticks must run eight ticks, discard one and carry half into the next frame. At 1 Hz, a one-second stall must request resynchronization even though no tick completes. Separate trials check the 240, 241 and 1,000 Hz budgets and a rate change during a tick. Each pending reset must be consumed exactly once. This test opens no window or audio device.

The audio recovery checks require an isolated stall to leave audio enabled. A second stall before a full second of smooth playback suspends it. A further stall restarts the interval. An explicit reset clears the history. Without intervention, exactly one clean second must request a single resynchronization, including when that second spans 24 frames at 24 Hz.

**First recovery result.** The 2026-12-30 run recorded in `core-second.log` failed after 125 successful checks. The timer still considered audio suspended after 24 clean frames at 24 Hz. Subtracting 1/24 from one second 24 times left approximately 3.75 × 10⁻¹⁶ s. The tested transport executable had SHA-256 `6B4706677E9E23F39193E798A1219AFB59B7A7231E2FB5B42A0EE2A0AEC3F781`.

**Corrected result.** The timer now accumulates elapsed time with [compensated addition](../engine/tick_clock.hpp) and accepts the adjacent double below one second. The 2026-12-30 rerun recorded in `transport.log` passed all 3,127 transport checks in 0.45 s. Recovery occurred on the expected frame at every integer rate from 1 through 1,000 Hz, including the original 24 Hz case.

## Hidden window in 0.4

The [window test](../tests/qa-player-window.cpp) drives the [native player loop](../player/window.cpp) with `SW_HIDE`, WARP and an empty scene without audio. A timer on the test thread sends synthetic messages only to that thread's own player window. It checks the window stays hidden and compares the caption with the actual playback state.

At 8 Hz, one right-arrow press while paused must advance 125 ms. Repeated or unfocused key messages must have no effect. Synthetic focus loss must clear pending actions and pause the clock. A normal resize must grow the hidden client area without resuming. In sequence mode, five-second seeks must reach the end of a 12.5-second timeline and Space must replay from zero. The simulation closes through the normal close message and the sequence through Escape. Both calls must return successfully and destroy their windows.

Both simulation and sequence passed in the same `transport.log` run. The hidden WARP test took 1.61 s, with a ten-second timer deadline per mode. It exercised the host message loop and caption without switching real focus, sending system input or testing visible scanout.

## Bound keyboard controls in 0.5

The third hidden-window trial assigns Space, Right, M and R to four different scene actions. The original simulation and sequence trials still run with no bindings. The new trial checks the caption and behavior of F6 for pause and resume, F7 for a single paused tick, F8 for mute and F9 for restart. A zero-gain track makes the mute control available without opening a decoder or audio device.

While running, each key must reach its assigned action without operating the player. Pausing or losing focus must clear those holds silently. A fresh press while paused must appear in the next F7 tick. The test reads the simulation's input inside that tick, then checks that key repeat preserves the hold, key-up delivers a single release and the following tick sees no edges. Restart must clear the clock and pending input, resume playback and preserve mute.

This trial sends synthetic key messages only to its own hidden window. It uses no physical input or controller bindings. The 0.4 results above cover the original two trials. All three passed on 30 December 2026 with the 0.5 Windows build. Separate [controller checks](qa-button-devices.md) used an injected reader.

## Refusals and scope

The CLI must reject an existing package, unknown or repeated playback modes and a disabled sprite with a missing dependency. Rejections must return a JSON error on standard error and leave no new package. The player must diagnose an existing snapshot, fractional ticks, incompatible clocks, a time past the sequence end and a missing packaged WAV, even for a silent snapshot.

For the final test, the manifest references a real PNG one directory above the package. CLI validation must accept it as an authoring scene. Opening it as a package must fail without writing a snapshot.

The [package checks](qa-package.md) cover media decoding and publication failures. The [playback checks](qa-playback.md) exercise the underlying clocks. Interactive presentation, audible output and hardware performance require separate checks.
