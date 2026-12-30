# Shutter sampling in the console

On 30 December 2026 the Windows x64 Release build passed **528 shutter checks in 60 launches**. The [Windows PowerShell test](../tests/shutter.ps1) took 14.01 s in the [final run](evidence/0.7.0/ctest.txt), which passed 59 of 59 tests in 123.75 s with zero skips. The native console used the WARP software rasterizer and completed all three movie exports. To repeat the test, use a trusted local build with the console and editor side by side.

```powershell
powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File tests/shutter.ps1 -Cli build/out/Release/meridian-cli.exe
```

## Pixel predictions

One unlit red box moves above an unlit black card in a 128 × 64 top-down frame. The vertical span is 4 m. The 1 m wide box moves from −3 to +3 m over 0.25 s. For normalized time `u = t / 0.25`, its horizontal center in pixels is `16 + 96 u² (3 − 2u)`. The center row is sampled at columns 20, 31, 46, 64, 82, 97 and 108.

At 4 fps, a 360° exposure centered at 0.125 s covers the entire sweep. Four midpoint samples put the centers at 20.125, 46.375, 81.625 and 107.875 px. Each covered probe receives one quarter of full linear red. The sRGB transfer function maps this to display code 137. Averaging display codes instead would give 64.

| Exposure | Red columns | Expected red byte |
| --- | --- | ---: |
| Nominal still at 0.125 s | 64 | 255 |
| Two samples at 360° | 31, 97 | 188 |
| Four samples at 360° | 20, 46, 82, 108 | 137 |
| Two samples at 180° | 46, 82 | 188 |
| Two samples at 360° clipped to the first half | 20, 46 | 188 |
| Two samples at 360° clipped to the second half | 82, 108 | 188 |

All other probes must be black. Every probe must be opaque. One sample or a zero-degree shutter must reproduce the legacy PNG byte for byte. Equivalent exposure durations at different frame rates must also agree. A wider sweep takes the box outside the final view to check that visibility and culling describe the last sample.

## Timing and output checks

The two endpoint frames test clipping before the midpoint samples are placed. For cuts at 0.125 s the test compares 0.124999999 s with 0.125 s. Both times round to the same single-precision value. The outgoing and incoming images must match the first and second half predictions, respectively. Cases cover a camera cut, a view change under a global override, and a cut on an enabled offscreen box. A disabled box must leave the whole exposure intact.

The movie fixture adds a short pulse to a 48 kHz mono PCM track. Legacy, zero-degree and four-sample exports each produced six H.264 samples covering 0.25 s at 24 fps. The legacy and zero-degree paths each evaluated six scene times. The four-sample path evaluated 24. The reported accumulation buffer held 131,072 bytes for active 128 × 64 stills and 921,600 bytes for the 320 × 180 movie. Both disabled paths reported zero bytes.

The test compares video and AAC sample timing tables, track timescales and AAC packet sizes. It also checks input hashes and 36 rejection cases for invalid options or existing destinations. These checks do not decode the shutter exports. The [media test](../tests/media.cpp) decodes separate pulse fixtures. A missing Windows H.264 or AAC encoder leaves movie acceptance open and returns 77.

## First trials and verification

The first integration stopped at the schema. Windows PowerShell 5.1 parses `180.0` as `System.Decimal`. The original check omitted that numeric type. The corrected test accepts it and continues to reject strings and booleans. The next run reached the first PNG. A black environment setting still produced (1, 1, 2) at (20, 32) because the [backdrop shader](../engine/shaders/scene.hlsl) adds a radial tint. The card isolates the exposure from this effect. All pixel expectations remained unchanged.

The corrected run measured red values 188 and 137 for half and quarter coverage. Disabled stills matched the legacy PNG byte for byte. Three movies retained identical H.264 and AAC timing tables and AAC packet sizes. A separate calculation reproduced 70 expected probe values across ten exposure settings. The smallest distance from a probe center to a box edge was 2.375 px. In isolation the movie table reader accepted one consistent synthetic example and rejected five malformed examples.

The first full run took 156.00 s, including 18.85 s for this suite. The [extracted editor](evidence/0.7.0/shutter.txt) passed the same 528 checks after the cancellation fixes. An [independent decoder](native-media.md) checked pulse and picture timing separately.

| Executable | SHA-256 |
| --- | --- |
| meridian-cli.exe | `5E93544E628F3BDB6DAF3E37884082810C9CF7695A28D7CC2B4BB96AE1B440C5` |
| Meridian.exe, final suite | `4D105BCA46DF42D396D7DCC65229B907ABD68E0C9AD4540D5EB01784A8EFF504` |
| Meridian.exe, initial full suite | `0106218DE6BEFF2E9BFCC69F679DC1B9FAEA1079F31448CAC31CEA3C29537570` |
| Meridian.exe, first direct run | `614A1F2903F9968047973254EC8B22A4C80F07A85DD49AA0BE996CC605BC1E9B` |

Related tests cover the [exposure schedule](qa-shutter.md), [renderer](qa-exposure.md) and [editor](qa-shutter-editor.md).
