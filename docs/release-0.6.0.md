# Meridian 0.6.0

Use the [camera menu](cameras.md) next to **Maximize viewport** to select **Isometric** in 2.5D or 3D, or **Top-down** in 3D. Select **Perspective** to return to the stored orbit angle. Use **View span** to zoom with an orthographic lens. In a fixed view, drag a selection across the working plane without changing its height. In 3D, Shift-drag adjusts height.

The camera choice travels with saved poses, portable projects and movies. Camera view changes between adjacent keys create cuts. The [command line](automation.md) and [standalone player](player.md) also accept `--view` for temporary overrides.

## Portable Windows x64 build

| Component | Bytes |
| --- | ---: |
| Editor | 2,415,616 |
| Player | 1,324,544 |
| Command launcher | 4,608 |
| License notices | 3,225 |
| Installed total | 3,747,993 |
| ZIP | 1,864,143 |

The installation grew by 26 KiB over [0.5.0](release-0.5.0.md). The six files in the [verified archive](evidence/0.6.0/verified.json) matched staging before and after extraction tests. The editor startup back buffer was byte-identical at 1,422 × 853. These figures exclude Windows components, user projects and build tools.

## Checks on 30 December 2026

- [All 53 Release tests](evidence/0.6.0/ctest.txt) passed without skips. The [extracted launcher](evidence/0.6.0/cli.txt), [player](evidence/0.6.0/player.txt), [replay](evidence/0.6.0/actions.txt) and [camera](evidence/0.6.0/camera.txt) suites passed 1,121 checks across 254 process launches in a Unicode path.
- [Native checks](evidence/0.6.0/checks.txt) include 435 camera checks and 385 independent geometry and timing checks. The initial top-down shadow calculation used the screen-up axis as the ground normal. Correcting the reference restored the corner contrast from zero to 148. The final 2.5D basis preserves the XY projection and places foreground objects above the plane. On both AMD and WARP, [419 checks with captures](camera-rendering.md) and [221 independent checks](qa-camera-render.md) passed per adapter.
- The [editor](workbench.md) passed 414 checks normally and 525 in capture mode. Its independent workbench suite passed 1,039 checks. An additional [135 camera editor checks](qa-camera-editor.md) covered picking, transforms, Undo, field guides, simulation and recorded cuts. A test click was corrected using the measured compact menu bounds.
- [Twenty-one image pairs](qa-camera-cli.md) were identical between player and CLI on WARP. The first perspective test used markers only a few pixels wide. A larger marker supplied a solid interior for exact color checks. The movie test verified six nonempty H.264 samples and the final visibility counts. It did not decode that movie for a pixel comparison.

The test scenes are calibration fixtures. The engine opens to an empty workspace. Two named projections and a finite depth range do not provide arbitrary orthographic orbit angles, unrestricted world size or a general performance comparison with other engines.
