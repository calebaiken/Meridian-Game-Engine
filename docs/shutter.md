# Exposure timing for stills and movies

`meridian::ShutterPlan` converts a frame timestamp into a bounded list of absolute sequence times. The same schedule works for a single still or every frame of a movie. The default shutter takes one sample at the exact input time. A perspective [aperture](lens.md) can still yield multiple views at that instant.

| Input | Limits | Meaning |
| --- | --- | --- |
| `fps` | Integer 1 to 240 | Defines the frame period, including for a still |
| `Shutter::samples` | Integer 1 to 32, default 1 | Number of equal-weight temporal samples |
| `Shutter::degrees` | Finite 0 to 360, default 180 | Divide by 360 to obtain the open fraction of a frame period |
| `Shutter::lensSamples` | Integer 2 to 64, default 8 | Views per instant for an open perspective lens. The whole shot must fit 256 views per frame. |
| `at(seconds)` | Finite 0 through scene duration, inclusive | Nominal frame time in seconds, in double precision |

## Exporting a frame or movie

Use the same shutter settings for a still and a movie to compare motion at a specific frame. These commands use frame index 3 at 24 fps, or 0.125 seconds, and require new output paths.

```powershell
meridian-cli render shot.meridian --time 0.125 --fps 24 --samples 4 --shutter 180 --out frame.png
meridian-cli movie shot.meridian --fps 24 --samples 4 --shutter 180 --out sequence.mp4
```

The console defaults to 24 fps. For a still, supply `--fps` together with `--samples` or `--shutter`. The export report's `samples` field is the requested count. `sampleFrames` counts the scene evaluations actually performed across the export. Check `lastFrame.exposureSamples` for the final output frame. One sample and zero degrees each preserve instantaneous rendering. See [temporal exposure](exposure.md) for the effect on image quality and GPU memory.

## Using the plan

Apply camera overrides before building the plan. Construct it once for a validated scene, then reuse it for any order of frames. Rebuild after edits to timing, key cuts, camera modes, object enablement or shutter settings. The plan owns its timing data.

For an initialized Meridian renderer, make one working copy of the authored scene. This example requests frame 3 of a 24 fps sequence.

```cpp
#include "engine/renderer.hpp"
#include "engine/shutter.hpp"
#include <stdexcept>

meridian::Scene scratch = authored;
const meridian::ShutterPlan plan(authored, 24, {4, 180});
const auto exposure = plan.at(3.0 / 24);
renderer.drawExposure(scratch, 1920, 1080, exposure);
if (!renderer.warning().empty())
    throw std::runtime_error(renderer.warning());
const auto pixels = renderer.pixels();
```

For each subsequent frame, pass `double(frameIndex) / fps` to `at`. A still can use any valid timestamp. The renderer evaluates the authored tracks and leaves the working camera, transforms and clock at the last sample. It does not advance physics or audio.

For another host, use `exposure.times[i]` with absolute [sequence seeks](playback.md). To approximate a uniform global shutter, accumulate each sample's linear light with weight `1.0 / exposure.count` before display conversion.

## How clipping works

An angle of θ degrees exposes a width of `θ / (360 × fps)` seconds centered on the frame. Intersect that interval with the timeline and the shot containing the frame. Divide the remaining width into `N` equal cells and use each midpoint. Renormalizing the weights to sum to one keeps a stationary image equally bright at the edges.

At 24 fps, 180 degrees gives a 1/48 second exposure. Four samples in an uninterrupted frame have offsets of `[−3, −1, 1, 3] × (1/384 s)`. At time zero the left half is clipped, so the sample times become `[1, 3, 5, 7] × (1/768 s)`.

* An incoming camera key starts a new shot when it has a cut flag or changes the stored view. This includes a view temporarily ignored by the scene dimension.
* A cut on an enabled object's transform track also bounds the whole frame. Editing locks have no effect. Disabled objects contribute no boundaries.
* The first key in a track has no preceding pose to cut from. Smooth keys and simultaneous duplicate boundaries cause no extra splits. Sprite frame changes and imported animation loops are sampled normally.
* At a cut, the incoming shot owns the exact timestamp. The prior shot ends strictly before it. Authored float key times promote exactly to double. A midpoint rounding onto the next cut moves back to the preceding representable double. Extremely narrow exposures can therefore repeat timestamps.
* With an odd sample count and no clipping, the middle sample is the exact input time. This keeps a sprite transition at 1/25 second on its intended frame. A clipped interval moves the middle sample to the center of the surviving exposure.
* A single requested sample, zero angle, or an interval that collapses to zero width returns one exact nominal sample. This includes a cut at the final timestamp when queried exactly at the end.

## Validation and cost

The default-constructed plan represents the single instant at zero. The scene constructor checks shutter settings, duration from 0.25 to 3600 seconds, and the range and strict ordering of camera and enabled transform key times. Call `validate(scene)` for the remaining scene rules. Bad arguments and out-of-range queries throw `std::invalid_argument`.

Construction visits the tracks once, then sorts and deduplicates the collected cut times. With `K` unique cuts, a valid query uses a binary search and at most 32 interpolations. It allocates no heap storage and never scans the scene. Only the first `count` entries of `Exposure::times` are active. Rendering cost still grows with the number of samples.

## Native verification

The 30 December 2026 Windows x64 Release run passed all 366 [shutter checks](../tests/shutter.cpp) and 4,034 [independent timing checks](qa-shutter.md). The native test covered both adjacent doubles at the 25 fps sprite boundary, exact cuts, timeline edits and invalid inputs.

Across 2,972 schedules, the independent test compared 54,239 midpoints with integer-based references. The largest difference was one double-precision spacing. All 16,384 intervals in the cut lookup test matched exactly. The 49,152 lookups and their verification took 12.5591 ms in the first run and 13.1554 ms in the [final run](evidence/0.7.0/checks.txt) on this machine. The test thread counted zero ordinary C++ allocations during that loop. This timing excludes plan construction and rendering.

Separate [renderer tests](qa-exposure.md) checked shot boundaries and linear-light accumulation. The [editor tests](qa-shutter-editor.md) found identical timestamps for eight H.264 packets and thirteen AAC packets at one and four samples. The [console tests](qa-shutter-cli.md) reproduced the original PNG byte for byte with either one sample or a zero-degree shutter. Packet timing alone does not establish decoded audio fidelity.

Repeat the CPU checks in a built Release tree with `ctest --test-dir build -C Release -R "^(qa-)?shutter$" --no-tests=error -V`.
