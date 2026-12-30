# Meridian 0.13.0

The perspective camera can shift focus during a shot. Select **Scene camera → Lens**, enter an aperture diameter in millimeters and put the focus plane at the subject's depth. Press **K** to store a camera key. Use **Ctrl+E** for a sampled preview and PNG, or **Export → Movie** for a sequence. The [camera guide](lens.md) explains axial distance, cuts and sample budgets.

The engine renders shifted views through a circular pupil. Each shutter time shares geometry, animation streams, tessellation and shadow passes across the lens samples. A sharp frame needs one view. An open pupil uses 2 to 64 views per shutter time, with a ceiling of 256 per output frame. The ordinary viewport, real-time player and orthographic projections stay sharp. Earlier scenes default to zero aperture.

## Download footprint

| File group | Windows x64 bytes | Ubuntu x86-64 bytes |
| --- | ---: | ---: |
| Editor | 2,575,360 | 2,365,080 |
| Player | 1,409,536 | 1,127,128 |
| Command launcher | 4,608 | 18,912 |
| Graphics libraries | 0 | 7,293,696 |
| License notices | 4,539 | 12,680 |
| Installed | 3,994,043 | 10,817,496 |
| Archive | 1,967,398 | 4,315,014 |

These figures exclude drivers, OS libraries, codecs, projects and build tools. See the [Windows archive verification](evidence/0.13.0/verified.json), the [Linux archive and loaded libraries](evidence/0.13.0/linux.json) and [Linux launch instructions](linux.md).

## Optical calibration

For the [three-depth test](../tools/check-lens.py), the targets sit at 2, 3 and 6 m. The perspective camera has a 25° vertical field of view, a 140 mm entrance pupil and a 3 m focus distance. At 640 × 360 the predicted blur diameters are 18.945, 0 and 18.945 pixels. The AMD readback gave 18.729, 0 and 18.729 pixels along each axis. The movie test decoded all 16 frames and tracked the contrast transfer from the near chart to the far chart. The isometric image was byte-identical with the lens open and closed.

For a fixed 256-view budget, the [pupil error check](../tools/check-pupil.py) compared 24,488 pixels inside the outer charts at 960 × 540 against an analytical spoke model. At 7/16 s, 4 times × 64 lens views gave an RMS error of 0.689 and a 95th-percentile absolute error of 1.340 on an 8-bit luma scale. At 32 × 8 the errors were 2.407 and 4.471. Center contrast exceeded 99.8% of the sharp reference in both cases. The measurement excludes the rims and hubs. The static chart favors lens samples. Fast-moving shots need a separate motion test and may favor more shutter times. See the [measurements and image hashes](evidence/0.13.0/optics.json).

## Verification on 30 December 2026

Source revision `49983ba45e4d2f19a0760a79db1d7b6ea3964acf` passed [84 Windows suites](evidence/0.13.0/ctest.txt) and [47 Ubuntu suites](evidence/0.13.0/ubuntu.txt). The [Windows checks](evidence/0.13.0/checks.txt) include lens readbacks, animated poses, near-pole camera continuity, near-eye tiled lights and sky stability after a 524,288 m translation. Separate tests compared 36 PNG exports per Windows adapter against 0.12. All matched on AMD and on WARP. The extracted ZIP passed 5,314 checks across 481 launches, followed by 45 dedicated lens command calls.

On Ubuntu, the editor and player used an SDL surface on a display reporting 0 Hz and a DXVK Native swap chain on a display reporting 60 Hz. All 14 PNG captures matched between the two displays. The preview's near, focused and far strips measured 44, 10 and 28 pixels in both captures. Across the six camera views on Windows WARP and Linux Lavapipe, 126 out of 384,000 pixels differed, with a maximum channel difference of two 8-bit levels. Peak landmark error was 0.0783 pixels on each backend. Decoded stereo pulses remained at samples 10,080 and 34,560 across the three motion-blur settings.

## Limits

Wide blur with few samples can show individual pupil images. Higher sample counts increase export time and accumulation consumes part of the internal render budget. Live Linux checks used Ubuntu 24.04 under Xvfb with software Vulkan and dummy audio. Physical Linux GPUs, speakers, gamepads, Wayland presentation and HDR outputs remain unverified. The editor and renderer are in development. No comparison has established Unreal Engine 5 parity.
