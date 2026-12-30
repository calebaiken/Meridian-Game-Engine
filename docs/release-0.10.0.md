# Meridian 0.10.0

Import a GLB with an [animated base color](color-animation.md), select a clip under **Model animation** and scrub the timeline. A shared material takes precedence. Choose **Material library → Original surface** to see the authored color again. The [model inspector](automation.md) also reports the animated channels and sampled linear RGBA values.

This release reads an optional `KHR_animation_pointer` track targeting a whole material base color factor. It supports step, linear and cubic interpolation. Other optional pointer targets are reported and skipped. Required pointer support and general material animation remain outside this release.

## Portable Windows x64 build

| Component | Bytes |
| --- | ---: |
| Editor | 2,526,208 |
| Player | 1,383,424 |
| Command launcher | 4,608 |
| License notices | 3,225 |
| Installed total | 3,917,465 |
| ZIP | 1,932,028 |

The installed footprint grew by 50.5 KiB over [0.9.0](release-0.9.0.md). The [extracted archive](evidence/0.10.0/verified.json) matched staging before and after the tests. The opening 1,422 × 853 frame matched the build byte for byte. A blank hidden editor used 53.2 MiB working set and 36.14 MiB private bytes. Its process CPU counter showed no increase over a 6.02 second idle sample.

## Verification on 30 December 2026

- All [73 Release suites](evidence/0.10.0/ctest.txt) passed in 211.39 seconds. A separate native editor run passed 638 checks. The extracted ZIP passed 4,959 checks over 435 launches, including [329 color checks](evidence/0.10.0/color-animation.txt).
- Each of AMD Radeon Graphics and Windows WARP passed 401 color rendering checks on 93 frames. The 42 static comparisons matched exactly on each. Each backend also reproduced all 36 fixed calibration frames from 0.9 byte for byte. See [measured results](evidence/0.10.0/checks.txt).
- The [Blender export checks](blender.md#three-export-checks) include a three-second color animation. Independent decoding of its 90 H.264 frames yielded a peak linear RGB channel-share error of 0.016582. Three separate shutter exports preserved audio and packet clocks.
- A color-only clip keeps its bind-pose vertex data. In an offscreen test, 1,024 hidden phases required zero pose evaluations. One visible phase required one. On a 60,000-vertex fixture, the color-only path avoided 2,880,000 bytes of vertex traffic per frame compared with an equivalent clip carrying an identity translation. The [benchmark](../tests/bench-color.cpp) measures CPU sampling and checksums separately from pixel equality. It does not establish a frame rate.
