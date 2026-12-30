# Meridian 0.9.0

Select one visible, unlocked box in a 3D scene. Under **Size**, open [**Face taper**](modeling.md), choose **Pick face** and click a highlighted face. Set **Face scale** to 50% to halve the two edge lengths of that face. **Apply** commits the preview as one undo step. **Cancel** leaves the object unchanged.

The [Blender modeling study](blender-modeling.md) informed the split between transforming an object and shaping its mesh. Meridian stores one local face and one scale per box. Equal shapes share GPU geometry. A draft stays in the viewport until you apply it. Imported models and the box's original physics collider stay unchanged. The interactive picker works in 3D. [Scene data and automation](modeling.md#scene-data-and-automation) also work in 2D and 2.5D.

## Portable Windows x64 build

| Component | Bytes |
| --- | ---: |
| Editor | 2,499,072 |
| Player | 1,358,848 |
| Command launcher | 4,608 |
| License notices | 3,225 |
| Installed total | 3,865,753 |
| ZIP | 1,907,109 |

The installed size grew by 24.5 KiB over [0.8.0](release-0.8.0.md). The [extracted archive](evidence/0.9.0/verified.json) matched staging before and after the tests. The opening 1,422 × 853 editor frame matched the build byte for byte. A separate hidden blank editor used 41.99 MiB working set and 35.58 MiB private bytes. Its process CPU counter showed no increase over 6.00 seconds after settling. This measures idle behavior only.

## Verification on 30 December 2026

- The first run passed 66 of 67 suites. The editor's [portable project](package.md#validation-and-publication) test encountered Windows error 5 during the final directory rename. An open child file reproduced that error. The owner of the original lock was not observed. Publication now checks again before each bounded retry and never replaces an existing destination. Tests covered transient and persistent locks, a competing publisher and staging files added or changed during the operation.
- The [final 67 Release tests](evidence/0.9.0/ctest.txt) all passed in 123.49 seconds. The separate native image run passed 620 editor checks. [Independent box checks](qa-box.md) covered 48 meshes, 115,276 ray pairs, 136 editor assertions and 587 rendering checks each on AMD Radeon Graphics and Windows WARP.
- The extracted ZIP passed 4,630 checks across 411 launches covering the [CLI](evidence/0.9.0/cli.txt), [player](evidence/0.9.0/player.txt), [actions](evidence/0.9.0/actions.txt), [camera](evidence/0.9.0/camera.txt), [shutter](evidence/0.9.0/shutter.txt), [model inspection](evidence/0.9.0/model-info.txt) and [face taper](evidence/0.9.0/box.txt). Both relocated player snapshots matched the corresponding CLI frames.
- All 36 fixed calibration images matched 0.8 byte for byte on AMD, and all 36 matched separately on WARP. The three Blender-exported GLBs retained their previous diagnostics. Three movie exports with different shutter sampling had identical decoded audio and packet clocks. See [recorded diagnostics](evidence/0.9.0/checks.txt).

The tool covers a single taper on a generated box. Arbitrary topology editing, tapered collision hulls and optional GLB material animation are outside this release.
