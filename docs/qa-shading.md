# Independent retro and shadow checks

**Passed on D3D11 hardware and WARP on December 29, 2026.** Each driver passed 439 assertions in the [07:46 UTC rerun](evidence/graphics/20261229-074603/console.txt). The [shading test](../tests/qa-shading.cpp) combines analytical fixtures with the [studio reference](checks/studio.meridian) identified by Mira. This verdict applies to the [recorded candidate](evidence/graphics/20261229-074603/inputs.csv) with `test-qa-shading.exe` SHA-256 `BE3E8E6F7D389400AAF331044C5908657812840612E2F101770A022737D005C5`.

## Fixed-size palette transitions

The renderer alternates Clean, Pixel16, Clean, Pixel32 and Pixel16 at 504 × 120. Each gray bar sits 0.00125 in sRGB above or below a quantization boundary. All three channels must match the expected output code exactly. The 378 probes span both sides of every transition in each palette. The color, ID and depth buffers must total 16 bytes per internal retro pixel and 12 bytes per internal Clean pixel. A further four bytes per output pixel hold the final display color. Using a constant viewport checks replacement of the existing color target when its format changes.

The [first run](evidence/graphics/20261229-073837/console.txt) failed one hardware case. An expanded [diagnostic run](evidence/graphics/20261229-074334/console.txt) found six discrepancies, all in Pixel32. At palette indices 32, 33 and 53 the hardware returned gray values 129, 133 and 214. The expected values from `round(255 × index / 63)` were 130, 134 and 215. Each discrepancy appeared twice, with equal RGB channels and the correct palette index. WARP matched all expected codes.

The [first manifest](evidence/graphics/20261229-073837/inputs.csv) and [diagnostic manifest](evidence/graphics/20261229-074334/inputs.csv) share the same library and generated shader header. The header’s SHA-256 begins with `50EEBA8C1B3E`. The second manifest already includes revised HLSL on disk. Its executable still ran the older compiled shader. The corrected build uses header `586B178F5BF6…` and explicitly rounds the palette to display bytes before output. All 378 probes then matched exactly on both drivers. The pass criterion stayed unchanged.

## Projected shadow contact

The camera and receiver rotate together by 23° around Y. Four signed diagonal sun directions exercise both axes of the receiver depth gradient. Clean and Realistic each compare a 161 × 161 central area with the receiver's own shadow casting on and off. An isolated planar receiver has no true occluder, so every channel must remain identical.

A box 0.45 units wide and 0.5 units tall then touches the plane. With the local sun vector proportional to `(a, b, −1)`, the box centerline at height `t` projects to `(−at, −bt)`. The nearest test point at height 0.22 falls within a few pixels of the visible silhouette. The test checks the receiver ID at every probe. All 24 interior points must darken by at least 24 green-channel codes. The eight points at height 0.85 are outside the projected box and may differ by at most one code.

On each driver the receiver had zero differences in 207,368 paired pixels. The smallest interior drop was 86 codes and all eight exterior points passed.

## Studio calibration

The 1280 × 720 comparison covers Pixel16, Pixel32, Realistic and Cinematic with directional shadows on and off. The 40% gray card occupies columns 452–491 and rows 112–299 of the sampled area. All 7,520 pixels in this area must remain unchanged. The central probe must pick object 28. The retro passes additionally require equal RGB channels at every block origin in both images.

Two base contacts at (337, 595) and (565, 637) must darken by at least 24 green codes. The same threshold applies to the dial at (1066, 490) in Realistic and Cinematic. The non-retro styles include a colored sky response, so their neutral-card comparison uses the matching shadow-off image.

Both drivers produced the same results. The retro block counts below combine shadows on and off.

| Style | Card pixels changed | Blocks with unequal channels | Base drops | Dial drop |
| --- | ---: | ---: | ---: | ---: |
| Pixel16 | 0 | 0 of 115,200 | 51, 51 | 51 |
| Pixel32 | 0 | 0 of 460,800 | 48, 48 | 48 |
| Realistic | 0 | Outside scope | 81, 79 | 80 |
| Cinematic | 0 | Outside scope | 78, 73 | 80 |

## Reproduction and limits

```powershell
.\build\out\Release\test-qa-shading.exe
.\build\out\Release\test-qa-shading.exe --warp
```

The first invocation attempts hardware and prints the actual driver. The [integrated rerun](evidence/graphics/20261229-075259/console.txt) used the [same shading binary and library](evidence/graphics/20261229-075259/inputs.csv). All measured colors, contact differences and pixel counts repeated exactly. Wall-clock timings varied considerably.

| Driver and run | Palette | Tilt and contact | Studio |
| --- | ---: | ---: | ---: |
| Hardware, 07:46 UTC | 136 ms | 387 ms | 1,018 ms |
| Hardware, integrated | 25 ms | 78 ms | 144 ms |
| WARP, 07:46 UTC | 549 ms | 1,327 ms | 3,871 ms |
| WARP, integrated | 97 ms | 182 ms | 1,529 ms |

Each timing includes fixture setup, multiple draws, texture readback and CPU comparisons. System load and cache state were uncontrolled. These measurements cannot establish steady-state GPU frame time. The checks also exclude the monitor color pipeline and extreme near-grazing angles.
