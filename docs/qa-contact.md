# Contact lighting checks

A nearby object should reduce light from the sky. Its presence should leave unlit art, emission and direct light alone unless a separate cast shadow covers the receiver. A sloped plane extending past the viewport has no local blocker.

## Run the checks

The native [lighting probe](../tests/qa-contact.cpp) needs the test build. The image comparison needs Python and Pillow. Use new output paths and keep the launcher beside its matching editor. The example compares the Windows 0.14 and 0.15 packages.

```powershell
.\build\out\Release\test-qa-contact.exe --hardware
.\build\out\Release\test-qa-contact.exe --warp
.\build\out\Release\test-shading.exe --budget
.\build\out\Release\test-shading.exe --warp --budget
$base = '.\bin-0.14.0\meridian-cli.exe'
$next = '.\bin-0.15.0\meridian-cli.exe'
python tools/check-contact.py $base $next qa/contact-hardware --hardware
python tools/check-contact.py $base $next qa/contact-software --warp
python tools/measure-contact.py $base $next qa/lighting-cost.json
```

The native tests read back actual render targets. They cover opaque depth, cutout coverage, transparent composition, environment and direct light, fog, shutter integration, bloom, lens samples, style changes and picking. The [animated mask test](../tests/qa-lens-poses.cpp) exercises deformation, changing coverage and disappearance. The high-resolution [budget probe](../tests/shading.cpp) requests more than 96 MiB of internal targets and verifies the bounded dimensions with and without ambient light.

## Distinguish edge detail from grain

The [comparison](../tools/check-contact.py) renders 14 fixed images per executable on one adapter. It records image hashes, the sample rectangles and limits in `report.json`. Only the candidate must pass. All differences below use 8-bit output codes.

The studio image is 1280 × 720. The origin is at the upper left. End coordinates are exclusive.

| Region | Top left | End |
| --- | --- | --- |
| Sphere grain | 530, 642 | 580, 648 |
| Wheel grain | 795, 552 | 936, 555 |
| Sphere shadow | 642, 557 | 660, 588 |
| Wheel shadow | 1150, 411 | 1170, 448 |
| Neutral card | 452, 112 | 492, 300 |

The contact probes are (337, 595), (565, 637) and (1066, 490). For the 256 × 192 square-step test, each strip is 32 pixels long. The near, middle and far strips span offsets [2, 8), [9, 14) and [23, 31) from the step.

* In the [studio](checks/studio.meridian), measure the RMS of horizontal green differences in two small regions clear of cast shadows. Limits are 1.5 codes below the sphere and 1.2 below the wheel. Where the earlier build exceeds a limit, the candidate also needs at least a 40% reduction. The width and midpoint of two cast edges may each drift by at most half a pixel. Three direct shadow probes must darken by at least 24 codes. The neutral card must remain unchanged when shadows toggle.
* Raise a square step above a plane. At all four sides the near strip must lose at least four green codes on average and at least two more than the middle strip. The distant strip may change by at most one code. A red direct light in a separate pass isolates leakage into the direct term. Its channel may change by at most one code.
* Parallel to each step, test adjacent pairs at 1× and 1.5× internal scale. Their combined RMS limits are 1.5 and 1.15 respectively. The 95th percentile must stay at or below three codes.
* For a 17-degree silhouette, integrate 32 × 32 subpixel centers for each of 688 reference pixels before applying the display transform. The 1.5× RMS must be at most 75% of the 1× RMS and within one code of the earlier 1.5× error or better.

The native boundary control tilts an isolated receiver by ±43° around each of two axes. With equal sample positions, Cinematic and Realistic should agree within a single code over the entire image. This catches depth samples clamped to the edge while their projected displacements still point offscreen.

## Timing

The [timing tool](../tools/measure-contact.py) alternates which executable runs first across six pairs. It collects 48 draws after eight warmups, checks each reported median and nearest-rank 95th percentile and requires complete GPU timing coverage. Both builds must use the same adapter and per-frame workload counters, allowing the expected change in target bytes. The four cases are the full studio, zero ambient, a single visible object without cast shadows, and the Realistic style.

Each summary array contains the median of the older runs, the median of the newer runs and the median of paired new/old ratios. Ratios with a zero denominator are omitted as `null`. Shared-host measurements include clock and scheduling variation and exclude display presentation. These controls do not measure offscreen occluders, full light transport or temporal stability in arbitrary moving footage.
