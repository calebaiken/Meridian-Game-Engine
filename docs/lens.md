# Circular aperture and perspective focus

Set a perspective camera's `apertureMm` above zero to enable depth of field. Larger diameters spread out-of-focus points farther across the image. Set `focusMeters` to the axial distance of the subject you want sharp. Use one scene unit per meter.

| Input | Range | Default |
| --- | --- | --- |
| `Shutter::lensSamples`, `Lens::samples` | 2 through 64 equal-weight views per shutter time | 8 |
| `Camera::apertureMm`, `Lens::apertureMm` | 0 through 250 mm entrance pupil diameter | 0, sharp |
| `Camera::focusMeters`, `Lens::focusMeters` | 0.05 through 3500 m along the camera's forward axis | 5 |
| `shutterIndex`, `shutterCount` | Zero-based index into 1 through 32 actual exposure times | 0, 1 |

With zero aperture, `sampleLens` returns one unshifted view and `blurDiameter` returns zero. The sample count still needs to be valid. For a subject off the optical axis, set focus to the dot product of its eye-relative position and the unit forward vector. This keeps a whole plane at that depth sharp.

## In the editor

Select **Scene camera**. Expand **Lens**, set **Aperture** in millimetres and **Focus** in metres. **Focus on target** uses the current distance to the camera's look-at point. It sets a value once. Record a new key with **K** at each end of a focus move. The editing viewport and real-time player stay sharp for interaction and playback.

Check **Export frame** to see the depth of field. **Current pose** includes unkeyed edits. **Recorded sequence** uses the camera and object tracks, with optional motion blur. The preview uses the same sample counts at a reduced resolution. Use the movie export to render the sequence. The CLI equivalent for a recorded frame is shown below.

```powershell
meridian-cli render shot.meridian --time 0.5 --fps 24 --samples 4 --shutter 180 --lens-samples 16 --out focus.png
```

For a still current pose in C++, use `renderer.drawStill(scene, width, height, lensSamples)`. It leaves the scene, time and transforms untouched. Use [drawExposure](exposure.md) for recorded frames. A sharp time counts once. A camera with a pupil counts once per ray. All times contribute equally even during an aperture change.

## Camera animation and saved scenes

The optional fields live on `camera` and on every `keys[i].camera` in a version 1 scene. This example moves focus from 2 to 8 m over two seconds while opening the pupil. At one second the camera focuses at 5 m with a 40 mm pupil.

```json
{
  "version": 1,
  "entities": [],
  "keys": [
    {"time": 0, "camera": {"apertureMm": 20, "focusMeters": 2}},
    {"time": 2, "camera": {"apertureMm": 60, "focusMeters": 8}}
  ]
}
```

Between keys in the same view, both values interpolate with the camera's smoothstep weight in millimeters and meters. An explicit cut or a change in stored view holds the previous lens until the incoming timestamp. The first and last keys extend to the ends of the timeline. With keys present, the base camera does not participate in sampling. Each omitted value takes its own default. Expanded `serializeScene` output includes both fields for patching. Compact files omit each default independently, preserving older sharp camera documents.

The helper `usesAperture(dimension, camera)` in `engine/camera.hpp` requires positive diameter and an active perspective projection. Flat 2D and active isometric or top-down views preserve the settings but stay sharp. A top-down tag stored in a 2.5D scene falls back to perspective. `hasAperture(scene)` checks the recorded camera track when one exists, otherwise the single scene camera. Apply any view override before evaluating it.

## Exposure cost

Construct a [shutter plan](shutter.md) after camera edits. For example, `meridian::ShutterPlan plan(scene, 24, {4, 180, 16})` requests four exposure times and sixteen views per open perspective pupil. This costs up to 64 views per frame. A sharp time costs one view. A zero shutter angle collapses to one time and still permits depth of field. Each `Exposure` retains the requested `lensSamples` even when its time interval collapses.

The plan enforces `maxExposureViews = 256` across the shot. If any sampled camera key can use the pupil, the maximum temporal count multiplied by `lensSamples` must fit. This conservative check can reject a plan even when an individual frame would be sharp or clipped to one time. A closed aperture throughout the shot or an entirely orthographic track costs at most 32 views. Examples with an open perspective pupil are shown below.

| Temporal samples | Shutter angle | Lens samples | Maximum views |
| ---: | ---: | ---: | ---: |
| 32 | 180° | 8 | 256 |
| 32 | 0° | 64 | 64 |
| 8 | 180° | 32 | 256 |
| 8 | 180° | 33 | Rejected at 264 |

## A 1080p example

For a 1920 × 1080 image, a vertical projection scale of 2 gives a focal length of 1080 pixels. A 50 mm pupil focused at 5 m gives a 10.8 px blur diameter at 2.5 m, zero at 5 m and 5.4 px at 10 m. These are continuous geometric predictions. The extrema of a finite set of samples can span less than the full diameter.

```cpp
#include "engine/lens.hpp"

const meridian::Lens lens{8, 50, 5};
const auto views = meridian::sampleLens(lens, 1.125, 2);
const double nearPixels = meridian::blurDiameter(lens, 2.5, 2, 1080);
```

Use the first `views.count` entries of `views.taps`. Each tap's `x` and `y` are signed meters along the original camera right and up axes. Keep orientation and field of view fixed.

1. Start each tap from the original view and projection. Move the eye by `right*x + up*y`. For a row-vector world-to-view matrix the equivalent operation subtracts `x` and `y` from `_41` and `_42`. Use just one of these two ways to offset the view.
2. In a left-handed perspective projection with clip W equal to camera depth, supply `_11` and `_22` as the scale arguments. Add `shiftX` to projection `_31` and `shiftY` to `_32`. Keep any prior projection offsets.
3. Use the displaced eye for view-dependent shading. Update culling and reconstruction from the shifted matrices. When recovering a view position from NDC, subtract the full projection shift before dividing by the projection scales.
4. Average the tap colors in linear light before display conversion. For [temporal exposure](shutter.md), call `sampleLens` at each sampled camera with the time index and the actual `Exposure::count`. Average the resulting time samples with equal weights. For orthographic views use the unshifted camera.

## Projection and blur

Let the point be `(X,Y,Z)` in the original camera, the focus distance be `F`, and the perspective scales be `sx,sy`. The displaced horizontal NDC coordinate is `sx*(X-x)/Z + sx*x/F` for a centered base projection. Relative to the pinhole view, its displacement is `sx*x*(1/F - 1/Z)`. The same relation holds for Y, with a sign flip when mapping to top-down screen pixels. Near and far subjects move in opposite directions. The shift cancels the eye displacement at every point on the plane `Z = F`.

With height `H`, focal length `H*sy/2` pixels and pupil diameter `D` millimeters, the continuous blur diameter is

```text
diameterPx = (D / 1000) * (H * sy / 2) * |F - Z| / (F * Z)
```

The horizontal and vertical diameters agree when `width*sx = H*sy`. The function uses the vertical scale. It subtracts depths before division to distinguish adjacent representable values at focus and combines powers of two separately to avoid overflowing intermediate products.

## Sampling quality and limits

Equal-area sampling of a circular pupil makes squared normalized radius `q = (r/R)^2` uniform on [0,1], where `R = D/2000` meters. A regular polygon with `k` taps represents weight `w = k/N`. Partition the unit interval by those weights, with midpoint `m` in each interval. A single ring uses `q = 1/2`. For multiple rings, use

```text
q = 1/2 + (m - 1/2) / sqrt(1 - sum(w^3))
```

The weighted midpoints have mean 1/2 and omit within-interval variance `sum(w^3)/12`. This correction restores the uniform variance of 1/12, giving a fourth radial moment of 1/3 for six or more views. The mean squared radius is 1/2 for every count. Opposite pairs or a closing point balance each polygon independently. Three or more views have isotropic second moments. Two views sample only one diameter. Eight views use two staggered squares.

At shutter time index `s` of `K`, each polygon rotates by an extra `2πs/(kK)`. The angles interleave across exposure times with no random state. Repeating the same inputs gives the same pattern on the same math implementation. Roundoff can differ between platforms. The C++ sweep in `tests/lens.cpp` covers all 33,264 count and shutter combinations, including centering and moment checks over 1,097,712 individual taps. It also tests the off-axis example above, neighboring depths and range errors.

Valid sampling uses fixed-size storage. Work grows linearly with lens count per time sample. Strong defocus at low counts can show individual samples. The 2 to 5 sample patterns have a single radius. Repeating these at many shutter times improves angular coverage but cannot fill the centre. For mostly stationary subjects try 32 to 64 lens samples. For a moving subject first allocate enough time samples to avoid stepping, then spend the remaining budget on lens samples. This geometric model preserves the base field of view and exposure. It omits focus breathing, diffraction, aberrations and vignetting.

In an isolated MSVC CPU run, `tests/lens.cpp` passed 2,392,462 checks and `tests/qa-lens.cpp` passed 2,843,139. The independent test compared 16,470 projected rays with world-space plane intersections. The maximum discrepancy was below 2.6 × 10⁻¹⁰ px in double precision. A separate float precision control at a world coordinate of 100,000 m lost all 64 offsets of a 5 mm pupil when adding them directly to the eye, leaving up to 3.21 px of uncanceled shift. These numbers characterize CPU arithmetic. Rendered images need separate checks for matrix precision, visibility, shading and accumulation.

Inputs must be finite. Perspective scales, image height and point depth must be positive. Invalid input throws `std::invalid_argument` even with a closed aperture. A shift or diameter that overflows double precision throws `std::overflow_error`. Extremely small values can round to zero.
