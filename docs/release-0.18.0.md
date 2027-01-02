# Meridian 0.18.0

## Blend two performances

In **Scene**, select a linked GLB model. Choose the starting **Clip** and a **Next clip**. Set **Start (s)** to 0.5 and **Fade (s)** to 0.5. Scrub the timeline from 0.5 to 1 second. The model moves from the first clip to the second, reaching an even mix at 0.75 seconds. The Cinematic inspector shows both clip indices and how much of the next clip contributes at the playhead. Hover over that row or focus it with the keyboard to see the clip names when available.

The two clocks share speed and looping. Set **Next offset (s)** to choose the entry pose. You can choose the same clip twice to move between poses within one performance. Speed zero holds the local poses while the mix advances. The editor and CLI use the same [timing rules](crossfade.md#timing).

Set **Fade (s)** to zero for a cut. During a motion-blurred export, the shutter stops at a visible cut, preventing the previous pose from leaking into the next shot. A positive fade keeps the full exposure through the transition.

## How it works

The engine blends local joint transforms, morph weights and linear material color before drawing one model. Multiple instances can reuse the result when their sampled poses agree. Both clips must belong to that model. Each instance currently supports one transition. There is no state machine, retargeting between skeletons or automatic foot locking.

The [scripted example](crossfade.md) includes the exact JSON fields, defaults and a render command. Scene validation checks the timing. Rendering and packaging also check clip indices against the linked file. Recheck the indices after re-exporting a model.

## Measuring the motion

The [mechanical iris](crossfade.md#check-a-moving-aperture) gives the two clips control of eight blades. The checker compares the opening with the projected geometry at each frame. The [measurements](evidence/0.18.0/iris.json) include 15 reference stills per device and the maximum error over each 72-frame H.264 export. They test continuous motion and timing on a known mechanism.

## Verification and size

[Source 06c4438](https://github.com/calebaiken/Meridian-Game-Engine/commit/06c443840307999925ec48cdfa963a97abaa9ac0) passed [105 Windows suites](evidence/0.18.0/ctest.txt). The [native and extracted checks](evidence/0.18.0/checks.txt) cover endpoint poses, rotation, opacity, morphs, the linked name cache, invalid indices and cuts inside a shutter interval. An out-of-range unsigned clip index had compared equal to the disabled sentinel in JSON. Scene load and the CLI now reject it, including nested values in edit guards. The [iris export](evidence/0.18.0/iris.json) measured a maximum radius error below 0.47 mm on both the Radeon GPU and the Windows software renderer.

The [tested Windows archive](evidence/0.18.0/verified.json) is 2,090,548 bytes compressed and 4,215,227 bytes installed. All seven installed files matched the archive. The extracted editor, CLI and player passed 5,314 checks across 481 launches. All 36 default reference images per device matched [0.17.0](release-0.17.0.md) byte for byte. The [installed studio profile](evidence/0.18.0/profile.json) records a separate 24-frame measurement on this shared host.

Linux changes have not been run. The latest tested Ubuntu package is [0.14.0](release-0.14.0.md).
