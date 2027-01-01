# Temporal exposure in the native renderer

A moving subject occupies different parts of the frame while a camera shutter is open. Meridian renders the scene at a series of times, averages the light reaching each pixel, then applies the display transform. A black surface that turns white halfway through a shutter contributes half a unit of linear light. In the Clean style at unit exposure that becomes sRGB code 188. Averaging the two finished images would give code 128.

Use the [shutter plan](shutter.md) to select the frame rate, angle and sample count. A 180° shutter at 24 fps covers 1/48 second. Start at four or eight samples and inspect the fastest silhouettes in the shot. Increasing samples reduces visible steps and increases rendering time. Shorten the angle for less motion blur. One time sample or zero degrees freezes motion. An open [camera aperture](lens.md) still gives depth of field at that instant. These settings affect the integration interval and the number of evaluations. The environment exposure setting still controls overall brightness.

## Native API

Create one reusable copy of a validated scene after applying camera overrides. Build the shutter plan once per shot. After a successful call the working scene holds the camera, transforms and animation time of the last sample.

```cpp
#include "engine/renderer.hpp"
#include "engine/shutter.hpp"
#include <stdexcept>

meridian::Scene scratch = source;
const meridian::ShutterPlan shutter(source, 24, {8, 180});
renderer.drawExposure(scratch, 1920, 1080, shutter.at(3.0 / 24));
if (!renderer.warning().empty())
    throw std::runtime_error(renderer.warning());
auto frame = renderer.pixels();
```

The lower-level `Exposure` holds up to 32 absolute double-precision times in seconds. `drawExposure` validates the complete active prefix before touching the working scene or the previous result. Count must be 1 through 32. Every active time must be finite and within the closed interval from zero through the scene duration. Repeated and unordered times are legal and receive equal weight. A manually supplied list can span a cut. The shutter plan clips samples to the current shot.

Each sample updates camera and transform tracks, sprite cells, imported animation poses, culling, shadows and surface shading. The renderer does not advance physics or audio. It omits editor grids and selection marks. With one effective view it uses the ordinary render path and retains picking. With multiple views a pixel can contain several objects and `pick` returns zero. The first rendering warning stops the exposure. An interrupted render leaves no partial image in `view` or `pixels`. Correct the underlying asset or scene problem and submit another exposure.

## GPU work and storage

Each view evaluates [Cinematic contact shading](lighting.md#cinematic-contact-shading) on opaque and cutout surfaces before drawing translucent layers. Cartoon outlines use that view's own IDs. The accumulation shader resolves supersampling before writing into one additive RGBA32F surface. Each time contributes `1 / count` divided equally between its views. For three times with 8, 1 and 1 views, the first eight views each receive 1/24 and the others each receive 1/3. The GPU performs bloom extraction, exposure, tone mapping and any retro palette conversion once on the mean. The host reads back one final RGBA8 image.

The additive shader and blend state are created only for an exposure with multiple views. This mode requires a renderable, blendable and sampleable RGBA32F format. On unsupported devices, use the sharp path with one instant and zero aperture. A subsequent ordinary or single-view draw releases the accumulation texture. Its size is independent of the number of samples.

| Statistic | Meaning after a successful draw |
| --- | --- |
| `exposureSamples` | Number of evaluated instants, including one for ordinary draws |
| `lensSamples` | Largest number of effective pupil samples at one instant, or 1 for a sharp frame |
| `exposureViews` | Number of actual color passes across all instants and pupil samples |
| `exposurePoses`, `exposureAnimatedBytes` | Total evaluated poses and animated vertex uploads across the exposure |
| `accumulationBytes` | Zero for one view. Otherwise 16 times the smaller width times the smaller height of the internal and output images |
| `targetBytes` | Logical bytes of output, working targets, accumulator, shadow maps and bloom targets, counting each once |
| `width`, `height` | Internal scene resolution. The requested output dimensions are preserved. |
| Geometry and asset counters | Values for the last instant. Its camera counts use the union of the sampled views. All pupil views at that time share camera draw packets, shadow maps and animated streams. |

The renderer limits the combined internal scene color, IDs, optional depth, indirect lighting and accumulation payload to 96 MiB. For internal area `P`, requested area `Q` and base cost `b` bytes per internal pixel, a multi-view exposure budgets `bP + 16 min(P,Q)`. Actual accumulator dimensions use the minimum on each axis. A single view uses only `bP`.

For example, at 1920 × 1080 output and 1.5× internal scale, a single Cinematic view with ambient contact keeps color, depth, IDs and indirect light in 2,880 × 1,620 × 16 bytes, about 71.19 MiB. A sampled exposure drops IDs and uses 2,880 × 1,620 × 12 bytes plus 1,920 × 1,080 × 16 bytes, about 85.03 MiB. At higher resolutions the renderer can reduce internal scale to fit. Output, readback staging, assets, bloom, shadow maps, driver padding and transient allocations sit outside that 96 MiB limit.

This is a finite, uniform global shutter. There is no rolling shutter or simulation interpolation. Subpixel edges, the precision of the individual HDR targets and hardware sampling can produce differences between adapters.

## Reading the calibration strip

The three panels show the same frame at 24 fps with a 360° shutter. From left to right the renderer evaluates one, eight and 32 instants. A pink sphere moves across a stationary platform between two colored markers. Its cast shadow moves with it. The center image shows ghosting, with several distinct overlapping silhouettes. The right image gives a smoother broad shape and shadow, but a row of bright points is still visible in the reflection.

This case moves the highlight much farther than its own width during a frame. On both test adapters, the brightest ridge at panel row 104 contained eight distinct peaks spaced 17–20 pixels apart with eight samples. With 32 samples the spacing fell to 3–5 pixels. To repeat that measurement, scan the green channel from column 100 through 259 in each 376 × 240 panel. Count interior values above 90 strictly brighter than their left neighbor and at least as bright as their right neighbor. These are fixture-specific observations.

For fast motion, judge the smallest bright feature as well as the overall silhouette. Going from eight to 32 evaluates geometry, animation, lighting and shadows four times as often. Bloom and final readback still run once, and the accumulator stays the same size. Total time depends on the scene and adapter. Reducing the shutter angle shortens the trail and the distance between samples. It also changes the intended look of the shot.

## Reproduction

The Windows test `test-exposure.exe` uses the WARP software renderer by default. Pass `--hardware` to require a hardware adapter. Add `--capture exposure.png` with an unused filename for three native calibration renders at 1, 8 and 32 samples. The test creates its own two-cell sheet and animated two-joint GLB. It exercises every legal sample count, cut boundaries, camera motion, moving contacts and outlines, bloom order, memory accounting, failure handling and recovery. The [independent suite](qa-exposure.md) also compares a moving silhouette with a continuous-time reference.

## Windows measurements on 2026-12-30

The `exposure` CTest ran 1,818 assertions on WARP. These include 1,440 individual pixel checks for neutrality and opacity across 32 counts. Explicit runs with capture added 12 checks and passed all 1,830 on each adapter. The independent renderer suite passed 251 checks in 42 exposures per adapter after the shader rebuild. These checks concern the native renderer before media encoding.

| Native readback | AMD Radeon | WARP |
| --- | ---: | ---: |
| Single sample and ordinary draw matched byte for byte | 18 of 18 modes | 18 of 18 modes |
| Two-cell sheet, equal black and white exposure | 188 | 188 |
| Peak sheet error across counts, in sRGB codes | 1 | 0 |
| Two-joint mesh at rest, posed and averaged | 0, 255, 188 | 0, 255, 188 |
| Moving contact pixels with at least eight codes of contrast | 767 | 762 |
| Peak contact prediction error, in codes | 1 | 1 |
| Peak outline prediction error over 600 moving pixels | 0 | 0 |
| Bloom thresholds 1.125 and 0.5 at mean light 1 and exposure 0.25 | 137, 188 | 137, 188 |

At 1920 × 1080 both runs kept the 2880 × 1620 scene surface and used 33,177,600 accumulator bytes. At 2048 × 1800 the 96 MiB working limit reduced both internal surfaces to 2022 × 1778. The resulting working payload was 100,663,248 bytes, 48 bytes below the limit.

Across the 1,140 × 240 capture strips, 84 of 273,600 pixels differed by more than two codes between adapters. The maximum channel difference was 48 at a platform edge. The RMS difference across all RGB values was 0.239 on the 0–255 scale.
