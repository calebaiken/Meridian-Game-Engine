# Meridian 0.16.0

## Give the sun an angular size

In **Scene camera**, enable **Cast shadows** and set **Sun diameter**. Try 0.53° with [Studio neutral references](checks/studio.meridian). A gap between an object and the surface that receives its shadow now softens the outline. Near contacts stay tighter. Use **Realistic** or **Cinematic** in 3D or 2.5D. Zero degrees keeps the original filter and is the default in existing files.

The [lighting guide](lighting.md#sun-diameter) describes the limits. On a test card 0.72 m off the floor at 5°, the expected edge width from a uniform disk was 6.91 pixels. The measured widths were 7.19 in Realistic and 7.06 in Cinematic. At 5° a wide edge can show faint bands. Long gaps are limited by a radius of 24 shadow texels. The effect reuses the existing map and adds no render target.

### GPU cost

The [studio measurements](evidence/0.16.0/sun.json) used a 1280 × 720 offscreen output on AMD Radeon Graphics, eight warm-up draws per style and 48 groups of four draws in rotating and reversed order. The table gives median ratios of GPU time within each group relative to the first 0° setting. The extra 0° draw is a noise check. Cinematic drew at 1920 × 1080 internally.

| Release build | Second 0° | 0.53° | 5° |
| --- | ---: | ---: | ---: |
| Realistic | 1.008 | 1.190 | 1.316 |
| Cinematic | 0.986 | 1.142 | 1.189 |

A separate three-build study used 144 groups per style and variant. Without early rejection (`compact`), 0.53° cost 1.249× and 1.190× the respective controls. With conservative caster bounds and compact loops (`bounded2`) the ratios were 1.182× and 1.134×. The unrolled version (`bounded1`) gave 1.179× and 1.162×. Its compiled scene shaders used 87,256 bytes against 73,376 with loops. The release uses the smaller version. Absolute times varied with system load. The ratios apply to this scene, machine and sample. Run `test-qa-sun --hardware --measure docs/checks/studio.meridian` to repeat the final measurement.

All three study executables had distinct hashes and gave identical sets of 20 calibration images. A separate candidate that duplicated an earlier executable was excluded before the comparison. In a second check, the pre-optimization and final engines gave matching PNG hashes and draw counts on eight scenes at 0°, 0.53° and 5°, on both hardware and WARP. This included a caster outside the camera, a narrow strip, sloped receivers, isometric and 2.5D views, and an empty shadow map. The engine executable identifies the build, since the two command-line launchers are identical.

## Probe many paths at once

Use [`cast SCENE --queries FILE`](cast.md#batch-queries) for up to 4,096 queries in one invocation. Results preserve order, including repeated probes and misses. C++ callers pass two equal-length spans to `Physics::sphereCastBatch`. The native solver visits colliders in groups of up to 32 probes, using caller-owned result storage.

In [96 paired trials per case](evidence/0.16.0/checks.txt), all 9,216 results exactly matched scalar calls. The independent suite counted no ordinary C++ allocations in 79,307 valid queries. The timing columns are for 32 probes. Tail latency can still favor the scalar path.

| Scene | Scalar median | Batch median | Pairs won by batch | 95th percentile of paired batch/scalar |
| --- | ---: | ---: | ---: | ---: |
| 8 bodies among 32,768 entities | 15.27 ms | 0.50 ms | 96/96 | 0.071 |
| 4,096 bodies | 6.94 ms | 5.46 ms | 86/96 | 1.102 |
| 4,096 bodies with rotated boxes | 8.83 ms | 4.85 ms | 96/96 | 0.710 |

## Windows package and verification

Source [0170fcf](https://github.com/calebaiken/Meridian-Game-Engine/commit/0170fcfa69da09b6c7f698aa6a2d1bb18479d83f) passed [96 Windows tests](evidence/0.16.0/ctest.txt), including 19,303 direct and 160,967 independent batch checks. Additional runs measured both rendering devices and exercised the editor at 150% display scaling. The [seven-file archive](evidence/0.16.0/verified.json) is 2,059,448 bytes compressed and 4,145,083 bytes installed, an increase of 82,432 installed bytes over [0.15](release-0.15.0.md). The extracted editor, CLI and player passed 5,314 checks across 481 launches from a Unicode path.

With the default sun setting, all 36 reference PNGs per device matched 0.15 byte for byte. The extracted CLI passed 75 batch checks and 60 single-cast checks. A 16-frame focus pull was decoded on each device. Three shutter configurations gave distinct movies with identical audio sample bytes and packet clocks. The idle editor had a 35.73 MiB working set over six seconds. The [installed profile](evidence/0.16.0/profile.json) is a separate offscreen draw sequence.

The updated Linux target and shader cache have not run under Linux for this revision. The latest tested Linux package remains [0.14.0](release-0.14.0.md).
