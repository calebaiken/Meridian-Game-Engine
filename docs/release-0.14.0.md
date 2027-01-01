# Meridian 0.14.0

Open **Performance** in the editor footer to see which viewport draws are expensive. Pin a spike to inspect the geometry, shadow work, pose evaluations and uploads behind it. Compare the pin with later draws as you edit. The [profiling guide](profiling.md) explains CPU submission, delayed GPU readings and how to repeat a measurement from the command line.

## Drawing and simulation

The profiler retains at most 240 draws. For the [studio measurement](evidence/0.14.0/profile.json) on AMD Radeon Graphics, the engine drew 31 visible instances and 101,504 triangles at 1920 × 1080 internally for 1280 × 720 output. After three warmups, 24 draws had a median CPU time of 0.285 ms and median GPU time of 14.023 ms. The 95th percentile on the GPU was 15.237 ms. These are offscreen measurements on one shared Windows machine. They exclude presentation and do not establish an interactive frame rate.

Physics now sizes its working storage to active bodies and reuses it across ticks. In [six paired runs](evidence/0.14.0/physics.json) with eight active bodies among 32,768 entities, the median of the run medians fell from 447.15 to 33.75 microseconds per step. Timing varied with scene and load. All 54 final state signatures across nine cases matched 0.13. The new solver made no ordinary C++ allocation requests during the 512 measured steps of each warmed case.

Separately, the [binary replay](qa-physics-trace.md) matched all 44,877,744 bytes across 3,888 ticks, 522,936 entity records and 230,901 ordered contact records on Windows. That check covers the recorded inputs and compiler. It does not guarantee bitwise agreement across architectures.

Animation now reuses pose work across lens samples, handles loop boundaries at fractional frame times and retires idle vertex streams under a shared memory budget. The [Windows checks](evidence/0.14.0/checks.txt) cover changes in visibility, camera cuts and moving focus.

## Download footprint

| File group | Windows x64 bytes | Ubuntu x86-64 bytes |
| --- | ---: | ---: |
| Editor | 2,625,536 | 2,418,344 |
| Player | 1,425,920 | 1,135,328 |
| Command launcher | 4,608 | 18,912 |
| Graphics libraries | 0 | 7,293,696 |
| License notices | 4,539 | 12,680 |
| Installed | 4,060,603 | 10,878,960 |
| Archive | 2,001,560 | 4,349,296 |

These sizes exclude system libraries, drivers, codecs, projects and development tools. See the [Windows inventory](evidence/0.14.0/verified.json), [Ubuntu inventory](evidence/0.14.0/linux.json) and [Linux startup instructions](linux.md).

## Verification on 1 January 2027

Source revision `9b00eeb8e76a1766acc5fac4bb17131453fc8cd8` passed [88 Windows suites](evidence/0.14.0/ctest.txt) and [50 Ubuntu suites](evidence/0.14.0/ubuntu.txt). The extracted Windows package passed 5,314 checks over 481 launches. The 36 matched PNG exports on each of AMD and WARP were byte-identical to 0.13 on that adapter. The command-line profiler recovered 240 of 240 GPU timings on each Windows adapter and on Ubuntu software Vulkan.

The Ubuntu editor and player ran under X11 with both a zero-refresh SDL surface and a 60 Hz DXVK Native swap chain. Fifteen of sixteen PNGs were byte-identical between those paths. Only the live timing readout and graph differed in the Performance capture. Across six camera views on Windows WARP and Ubuntu Lavapipe, 126 of 384,000 pixels differed by up to two 8-bit levels per channel. Peak projected landmark error was 0.0783 pixels on each backend. The optical checks decoded all 16 frames of a focus pull.

The Ubuntu tests used Xvfb, software Vulkan and dummy audio. Physical Linux GPUs, speakers, gamepads, native Wayland and HDR presentation remain unverified. See [0.13](release-0.13.0.md) for the original lens calibration.
