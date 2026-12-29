# Independent tiled lighting checks

**Pass on December 29, 2026.** Hardware and WARP each passed 61 assertions and 338,934 channel comparisons. The maximum difference from the independent reference was two display codes on each driver. Both commands exited successfully. The initial `test-qa-lights.exe` had SHA-256 `E142F532DE37A5ED4CC5E8B2FA01C0C828A4CC4CC637787760F3056F1AA7CC1C`.

| Frame | Lit pixels | At seams | In partial tiles | Peak RGB error |
| --- | ---: | ---: | ---: | ---: |
| Separated lights, 259 × 131 | 8,590 | 4,294 | 605 | 2 |
| Overlapping lights, 259 × 131 | 27,973 | 6,650 | 561 | 2 |
| Spot at 18° pitch and 26° yaw, 181 × 125 | 730 | 189 | 0 | 2 |
| Spot at −22° pitch and 38° yaw, 177 × 127 | 936 | 214 | 0 | 2 |

The atlas receiver changed from red and green (145, 0) to (0, 145) after swapping priority by ID. Moving the red source farther from the camera changed the pair to (147, 0). The moving GLB produced red values of 15, 128, 15 and 128 for the blocked, open, returned and disabled-caster states on both drivers.

The [07:25 UTC retest](evidence/graphics/20261229-072512/console.txt) after bloom integration used [test-qa-lights.exe](evidence/graphics/20261229-072512/inputs.csv) with SHA-256 `D63BA4B161B15C0702C804F43ACB4B5D8B86CE0958A6F1B0A321C86E8F023F39`. The hardware and WARP output each matched the corresponding initial log byte for byte. Both drivers also passed the 43 checks in `test-lighting.exe`.

The [test](../tests/qa-lights.cpp) reads rendered images and compares them with a scalar reference. Run both commands after building the Release target. The first command may fall back to WARP, so confirm the printed driver.

```powershell
.\build\out\Release\test-qa-lights.exe
.\build\out\Release\test-qa-lights.exe --warp
```

## Independent light sum

The camera is at (0, 0, −4), looking at a white XY panel at Z = 0 with a vertical field of view of 90°. A pixel at column `i`, row `j` corresponds to `x = 4(2i + 1 − width)/height` and `y = 4(height − 2j − 1)/height`. The reference evaluates all active lights at every pixel independently of tile masks.

For a white metal at roughness one, Schlick reflectance is one, the GGX normal distribution is 1/π and the correlated Smith visibility is `1/[2(N·L + N·V)]`. The direct response before color, intensity and attenuation is therefore `(N·L)/[2π(N·L + N·V)]`. Clean style uses `0.3(N·L)`. Each emitter contributes its linearized RGB times intensity times

```text
[1 − (distance / range)⁴]² / max(distance, radius)²
```

within range and above the receiver. The contribution is zero elsewhere. The spot reference constructs its axis from pitch and yaw, then applies a cubic smoothstep between outer and inner angle cosines. Realistic output passes through the ACES fit followed by sRGB. Clean uses sRGB alone. Each measured channel must be within three display codes of its double-precision prediction.

## Cases

| Case | What would fail |
| --- | --- |
| 128 separated point lights on a 259 × 131 frame | A missing bit, incorrect RGB transfer, bad range or radius, or missed pixels at the 16 × 16 tile junctions and partial edge tiles |
| 128 lights overlapping every tile | Dropped high mask words, fewer than 19,584 light references or a stale mask on the following dark frame |
| Two rotated spot orientations | Pitch or yaw inversion, incorrect inner coverage, incorrect penumbra or stale coverage on resize |
| Three point lights and four spots | Splitting the six faces of one point across the 16-face budget, losing illumination when shadows are unavailable or using submission order to resolve equal distances |
| Moving GLB under a uniform HDR sky | Dropped off-camera caster, stale depth after a seek, leakage at the +X/+Z face boundary, or loss of indirect illumination under a local shadow |

The atlas fixture blocks the center ray from every source. Only the emitter denied a shadow allocation can illuminate that pixel. A change of object ID and then a change of distance must transfer the unshadowed contribution between red and green. The point shadow fixture checks three rays, two pixels to either side of the center and the center itself. The moving caster never enters the camera frustum. Sky energy uses the [independent DFG reference](qa-sky.md).

The test counts illuminated pixels with a reference channel above 0.01 in linear light. The seam count includes either pixel column or row adjacent to a 16-pixel boundary. The partial-tile count includes pixels at the right or bottom fringe. These groups may overlap. Comparisons cover the entire rendered field regardless of the coverage threshold.

This suite covers two local-light shading models, a fixed planar receiver and selected shadow interiors. It does not characterize penumbra quality, atlas filtering at every face boundary, arbitrary materials, all camera transforms or interactive frame rates.
