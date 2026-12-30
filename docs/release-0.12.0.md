# Meridian 0.12.0

Meridian now runs natively on Windows x64 and Ubuntu 24.04 x86-64. The editor opens on an empty grid. The scene format, camera views, animation and physics are shared. The executables, multimedia services and desktop integration are specific to each platform.

Use the [Linux setup and build guide](linux.md) for runtime packages, archive verification and launch commands. Use the [Windows build instructions](../README.md#build-and-test) for the desktop build. Keep relative project asset paths and regenerate a portable player on the target operating system.

## Portable file sizes

| Component | Windows bytes | Linux bytes |
| --- | ---: | ---: |
| Editor | 2,541,056 | 2,332,312 |
| Player | 1,392,128 | 1,110,736 |
| Command launcher | 4,608 | 18,912 |
| Bundled graphics libraries | 0 | 7,293,696 |
| Notices | 4,539 | 12,680 |
| Installed | 3,942,331 | 10,768,336 |
| Archive | 1,947,339 | 4,293,615 |

These totals exclude system libraries, media codecs, drivers and the build environment. The [Windows ZIP verification](evidence/0.12.0/verified.json) and [Linux file inventory](evidence/0.12.0/linux.json) record the exact downloads. Each Linux GUI executable resolves the two DXVK Native libraries relative to its own directory. The launcher executes its sibling editor in command mode.

## What ran on 30 December 2026

The Ubuntu job built revision `677b3528705a0fe75c398afa584b4349630e165e`. The [42 Linux suites](evidence/0.12.0/ubuntu.txt) passed in 6.87 seconds. These included checks for atomic file operations, virtual controllers, image loading, media, scene packaging and command-line use without a display.

The desktop checks separately extracted the release, moved it to a directory with spaces and Unicode, ran the editor and created two portable projects. Both projects still worked after moving the original installation and scene out of the way. A sequence snapshot matched the corresponding CLI frame exactly. A single input tick moved an independently measured marker to the expected position. The editor accepted Ctrl+P and Escape. The player accepted transport, mute, input and single-step commands.

Early Ubuntu attempts identified a kernel macro collision, an X11 capture timeout and an interactive player crash. The affected DXVK version [converts SDL refresh rates](https://github.com/doitsujin/dxvk/blob/v2.6.2/src/wsi/sdl2/wsi_monitor_sdl2.cpp#L84-L88) and [computes a period by dividing by the rate numerator](https://github.com/doitsujin/dxvk/blob/v2.6.2/src/util/util_misc.h#L22-L26). No crash stack was collected. The shipping editor and player read the actual reported rate before choosing presentation. In an isolated X11 display with an unknown rate, both reported 0 Hz and used the SDL surface transfer. A second display reported 60 Hz and both used DXVK swap chains. All 12 PNG files matched byte for byte between those two sessions.

The Windows source came from `669f959c6c40e05e282f920afd18233243ca4561`. The subsequent Linux fix was confined to Linux code, Linux validation and instructions. All [78 Windows suites](evidence/0.12.0/ctest.txt) passed again after relinking the measured toolbar button. The [recorded checks](evidence/0.12.0/checks.txt) include AMD and WARP tests, animated GLB colors and camera projections. A separate editor capture passed 651 checks. The extracted ZIP passed 5,314 checks across 481 launches. A hidden blank Windows editor used 26.46 MiB working set and 35.79 MiB private bytes, with 0.00 seconds of CPU time measured over 6.06 seconds after settling.

Across 18 camera landmarks the largest centroid error was 0.0783 pixels on each software backend. The decoded RGB comparison between Windows WARP and Linux Lavapipe found 126 different pixels out of 384,000. The largest channel difference was two levels on an 8-bit scale. Each platform exported three 29 fps movies with distinct exposures. The decoded 48 kHz audio was identical across those three exports on each platform. The two codecs produced different packet counts across platforms, with the same pulse locations at samples 10,080 and 34,560.

## Limits

The Linux runs used Mesa software Vulkan, Xvfb and dummy audio. They do not measure physical Linux GPU performance, live speaker output, physical gamepads, native Wayland or HDR displays. DXVK reported missing monitor metadata on the virtual swap chain. The command palette's footer is tight with DejaVu Sans. Hardware controls, broader display coverage and color management need separate testing. The current engine has no demonstrated parity with Unreal Engine 5.
