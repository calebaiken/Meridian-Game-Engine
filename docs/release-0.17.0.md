# Meridian 0.17.0

## Shape the edge of a box

Select a box and open **Bevel** beside **Size**. Set a radius in metres and a step count. Three steps per half arc make six across the corner. If a side becomes too narrow, the inspector displays the effective radius. Widen the box and the original request returns. **Reset** restores the sharp shape. Undo works for each edit.

The [modeling guide](modeling.md#round-box-edges) explains how animation, taper, UVs and the 49% limit interact. Each visible radius uses the same surface for the lit pass, sun and local shadows. A bevel changes rendered geometry, silhouette and picking. Collision boxes and the face-edit cage keep their original shape. Very small radii can vanish at extreme aspect ratios or large world coordinates.

### Compare four finishes

Open the [dial comparator](checks/comparator.meridian). This fixture uses native geometry and lights without linked assets. The first metal sample has a sharp edge. The three to its right have 20, 36 and 52 mm radii. Set **Sun diameter** to 0° to compare the highlights with sharp shadows, or to 5° to inspect the penumbra.

The [1280 × 720 image checks](evidence/0.17.0/comparator.json) compared the same framing and lamps on AMD Radeon Graphics and WARP. Nine rounded boxes raised the visible triangle count from 8,076 to 24,300 and the camera draw count from 9 to 13. Reported asset payload went from 147,504 to 516,752 bytes. The render target payload stayed at 74,612,736 bytes. Sizes and radii share a template for a given step count and taper scale.

On the authored 2.1° frame, 49 of 921,600 pixels had any RGB channel differ by more than two codes between devices. All 49 had at least 20 codes of local contrast in a 3 × 3 neighborhood. The largest difference was 93 codes at (547, 177), on the dial rim. Fine dial marks show stair steps, wide shadows can show faint bands and the low reflection on copper has a rectangular transition. There were no visible gaps between the faces or under the feet in the eight test images.

## Change how a body falls

In **Physics**, select a dynamic body and edit **Gravity scale**. Enter 0 for a body that feels no uniform gravity. Enter −1 to reverse its weight. Mass, contacts, impulses and local fields still act independently. Scale is stored per body in 2D, 2.5D and 3D. The range is −10 to 10. The [solver notes](native-physics.md) cover mixed stacks, sensors and the two collision paths.

With the default scale of 1, [3,888 fixed ticks](qa-physics-trace.md) produced the same 44,877,744 bytes as the earlier Windows reference, including the signs of zero. The run covered 522,936 body records and 230,901 contacts. These short trajectories check compatibility on this host. They do not establish determinism across platforms. The Windows entity structure grew from 344 to 352 bytes.

## Verification and size

[Source 274012a](https://github.com/calebaiken/Meridian-Game-Engine/commit/274012a01eff9d1ae75567fb0891a926de3874b0) passed [101 Windows suites](evidence/0.17.0/ctest.txt). The [native checks](evidence/0.17.0/checks.txt) exercised rounded geometry, clipping, simulated contacts, editor undo and 150% display scaling. The gravity suites ran 22,858 direct and 31,279 independent checks. Additional command-line tests ran 46 bevel and 52 gravity calls.

The [tested Windows archive](evidence/0.17.0/verified.json) is 2,073,692 bytes compressed and 4,178,363 bytes installed. All seven installed files matched the archive. The extracted editor, CLI and player passed 5,314 checks across 481 launches. All 36 default reference images per device matched [0.16](release-0.16.0.md) byte for byte. The [installed studio profile](evidence/0.17.0/profile.json) records a separate 24-frame measurement on this shared host.

The updated Linux source and shader cache remain untested on Linux. The latest tested Ubuntu package is [0.14.0](release-0.14.0.md).
