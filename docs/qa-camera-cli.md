# Camera views in the console and player

On 30 December 2026, Meridian 0.6.0 passed **360 camera checks across 106 launches** both in the Windows x64 Release test run and in the [portable package test](evidence/0.6.0/camera.txt). Each run matched all 21 pairs of WARP renders and player snapshots byte for byte and exported six H.264 frames. The [full Release run](evidence/0.6.0/ctest.txt) passed 53 of 53 tests in 114.81 s with zero skips. The camera CLI test took 24.04 s.

## Camera results for the revised 2.5D orientation

| Test | Result | What it establishes |
| --- | ---: | --- |
| [Camera implementation](../tests/camera.cpp) | 435 passed | Projection, camera sampling and storage |
| [Independent camera math](qa-camera.md) | 385 passed | Signed displacements, rays, grid positions and simulation invariance |
| [Renderer](../tests/camera-render.cpp) | 413 passed | Native drawing and picking with the camera projections |
| [Independent renderer](qa-camera-render.md) | 221 passed per adapter | AMD and WARP each matched all 117 object IDs in 62 draws |
| [Editor](qa-camera-editor.md) | 135 passed | Headless editor input, camera state and viewport behavior |
| [Console and player](../tests/camera.ps1) | 360 passed | Saved views, temporary overrides, sequence cuts and movie export |

The first console trial failed on a Free-view color probe. At the expected positions the 0.8 m boxes read `FE0000` and `0000FD`. With a 40 px focal length and depths of 12 and 14 m, their widths at center depth were only 2.67 and 2.29 px. Increasing each side to 1.5 m gave the probes more interior coverage. Two direct reruns on the original executables passed with the original coordinates and exact `FF0000` and `0000FF` requirements. The script now reports the observed RGB values on failure.

## Independent pixel checks

The 160 × 80 frame has its origin at the upper left. Red and blue unlit boxes sit 2 m from the target along +X and +Z. The following probes check the [projection geometry](camera-rendering.md) separately from file equality.

| View | Red +X pixel | Blue +Z pixel |
| --- | ---: | ---: |
| 3D Free, 90° vertical field of view | (86, 40) | (80, 40) |
| 3D Isometric, 8 m span | (94, 48) | (94, 32) |
| 3D Top Down, 8 m span | (100, 40) | (80, 20) |
| 3D Top Down, 10 m span | (96, 40) | (80, 24) |
| 2.5D Isometric, 8 m span | (94, 32) | (80, 56) |

In 2.5D, +Z lands below the target and foreground motion along −Z rises. A sequence without an explicit cut held Isometric at 0.499999999 s and switched to Top Down at 0.5 s. These times coincide at single precision. Forcing Top Down at 0.25 s retained the earlier 8 m span until the cut.

The script also checks schema defaults, legacy scenes, and views saved on cameras and keys. Recognized views unavailable in a dimension survive a save and use Free while inactive. Restoring 3D reactivates the saved key. Explicit requests for unavailable views, duplicate flags, missing values, invalid names and invalid JSON types must fail without producing the requested output. Scene hashes guard against accidental edits.

## Movie evidence

The silent 320 × 180 clip runs for 0.25 s at 24 fps. Its authored camera changes to Free at 0.125 s. At the last sample, 5/24 s, the unmodified still render reported both boxes visible. With `movie --view topDown`, the 8 m vertical span excluded the second box at +8 m on Z. The movie report counted one visible and one culled.

Both MP4 files were 1,553 bytes. The script checked the single video track, the `avc1` sample description and six nonempty sample sizes against the media payload. The camera evidence comes from the renderer's last-frame counts. Decoded video pixels were outside this check.

## Reproduction

Run from the repository root with trusted adjacent console, editor and player executables.

```powershell
powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File tests/camera.ps1 -Cli build/out/Release/meridian-cli.exe
```

CTest registers this as `camera-cli`. A recognized unavailable H.264 encoder gives exit 77 only after checking for partial files. A skip leaves movie acceptance open.

The Release executables matched the copies in the [verified archive](evidence/0.6.0/verified.json). The two earlier direct trials used a different editor build and the same player.

| Artifact | SHA-256 |
| --- | --- |
| Meridian-0.6.0-win64.zip, 1,864,143 bytes | `EE458505817A885C52E3A34E33301C654A1AEF0DA727E96CFD5EA2FDE1F3EE77` |
| meridian-cli.exe | `5E93544E628F3BDB6DAF3E37884082810C9CF7695A28D7CC2B4BB96AE1B440C5` |
| Meridian.exe | `9C76383EAAAD352B0B63067D8C479ACC646E9570124B2EFF436B16725C81505D` |
| MeridianPlayer.exe | `F20903EAA364523F7FBDB2C552B8CAD174CD5E0B1F1C525D9CD4AE8257C8B302` |
| Meridian.exe, earlier trials | `4320888F6C3ECBFC311DE56D4855BB25471008C2037BBDF8F1E51B31A6D3455D` |
