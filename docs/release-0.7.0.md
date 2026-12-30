# Meridian 0.7.0

The [Cinematic workspace](workbench.md) now exports motion blur for PNGs and H.264 movies. Choose **Recorded sequence** for a still that uses the saved keyframes. Choose **Current pose** for a sharp still of an unkeyed edit. Movies use the recorded sequence. Motion blur starts off.

## Controlling exposure

At 24 fps, 180° covers up to 1/48 s. Eight samples give eight evenly spaced scene evaluations within the available interval. A shutter that would cross a camera cut, a projection change or a cut on an enabled object stops at that boundary. The incoming pose owns the cut itself. See [timing](shutter.md), [rendering](exposure.md) and the [automation reference](automation.md).

The renderer averages samples in linear light before bloom, tone mapping and palette conversion. Multisampling includes imported animation, sprite cells and shadow passes. It increases render work. At 1920 × 1080 the extra accumulation surface uses up to 33,177,600 bytes, independent of the number of samples. A sharp frame skips it. Internal image resolution can drop to meet the 96 MiB scene target budget.

## Portable Windows x64 build

| Component | Bytes |
| --- | ---: |
| Editor | 2,458,112 |
| Player | 1,346,048 |
| Command launcher | 4,608 |
| License notices | 3,225 |
| Installed total | 3,811,993 |
| ZIP | 1,880,012 |

The installation grew by 62.5 KiB over [0.6.0](release-0.6.0.md). The [six extracted files](evidence/0.7.0/verified.json) matched staging before and after all launch tests. The editor startup back buffer matched the build byte for byte at 1,422 × 853. A separate hidden blank editor used a 34.34 MiB working set and 35.66 MiB private bytes. Its process CPU counter showed no increase over 6.01 seconds after settling. That observation does not estimate interactive performance or peak memory.

## Checks on 30 December 2026

- [All 59 Release tests](evidence/0.7.0/ctest.txt) passed in 123.75 seconds with no skips. The extracted [launcher](evidence/0.7.0/cli.txt), [player](evidence/0.7.0/player.txt), [input](evidence/0.7.0/actions.txt), [camera](evidence/0.7.0/camera.txt) and [shutter](evidence/0.7.0/shutter.txt) suites passed 1,649 checks across 314 launches from a Unicode path.
- [Sharp image comparisons](evidence/0.7.0/checks.txt) against 0.6 matched byte for byte for all 36 combinations of projection, dimension and style on each of AMD and WARP. Comparisons stayed on the same adapter.
- The [CPU schedule tests](qa-shutter.md) passed 366 direct and 4,034 independent checks. The maximum timing difference over 54,239 midpoint comparisons was one double spacing. The [GPU tests](qa-exposure.md) covered skinned meshes, outlines, cuts, bloom order and contact shading. Engine and independent tests also ran with a hardware device.
- [Editor tests](qa-shutter-editor.md) reproduced a last-frame replacement bug and two deferred input cases. Cancel and Escape now preserve the previous movie, including after a mouse wheel or a secondary-button press. The final run passed 259 independent shutter editor checks. Separate editor runs passed 440 normal and 560 capture checks. The harness exercised the actual editor with synthetic input.
- An [independent decode](native-media.md) of three 29 fps exports found distinct image sequences at 1, 3 and 8 samples. All packet clocks and all 48,127 decoded stereo sample frames matched across the three exports. The two pulses began at samples 10,080 and 34,560, exactly 210 and 720 ms. The short AAC tail is included in the comparison.

## Limits

Fast highlights can leave visible gaps between samples. The maximum of 32 samples reduces banding without eliminating every artifact. Use a shorter shutter for smaller trails. Physics simulation stays separate from recorded movie export. The audio comparison covers generated pulses and codec timing. It does not assess listening quality, speaker latency or every third-party encoder. Production-scale asset streaming, indirect lighting and path tracing remain open.
