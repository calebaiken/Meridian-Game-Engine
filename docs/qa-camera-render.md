# Independent camera rendering checks

**The revised 0.6 camera renderer passed on AMD hardware and WARP.** The 2.5D isometric foreground now rises along −Z. The 3D reference geometry, all tolerances and the XY diamond stayed unchanged. The test uses native D3D11 offscreen rendering, RGBA8 readback and the public object picker. Its only geometry is boxes and planes.

## Revised 2.5D results

Both adapters placed the yellow foreground marker at (192, 62.6659) against (192, 62.6803) expected. The +Z marker moved below the target to (192, 193.334). The X and Y markers remained at (248.531, 95.3371) and (135.469, 95.3371). The reflected sky stayed within one display code at both distances.

| Adapter | Checks | Draws | Correct IDs | Exact card masks | Peak RGB error over 23 images | Minimum shadow contrast |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| AMD 1002:164c | 221 | 62 | 117/117 | 18/18 | 2 | 120 |
| WARP 1414:008c | 221 | 62 | 117/117 | 18/18 | 2 | 120 |

Both logs report zero failed groups for the independent renderer. The three targets in the independent CTest run were camera math, rendering and editor QA. This signoff covers the renderer fixture only. The following local SHA-256 values identify the source, executable observed after the run and recorded logs.

| Input or result | SHA-256 |
| --- | --- |
| Revised independent source | `953affc54902ef4cd66c963b7099ba9397027eee4184f96d350e5c2490ee4176` |
| Independent executable | `f49544dccc1efe712922353dd6fc9ea8c7a062082aba96cf680f081c5d60adf7` |
| `layered-independent.log` | `fae8eb2960c3675beedc3356f4d2b7ee7e4784191ce6eb12e45c0616a25ec55e` |
| `layered-compare.log` | `d92c9c553a7e7eee89094fde1f599fb7c84a78f54eea0ea4613b3ed222dbba13` |

## Earlier shadow repair, before the 2.5D revision

The same test source ran before and after the work-plane correction. Each explicit adapter run completed 218 checks in 62 draws, including 116 object ID probes. All 18 projected card masks matched exactly. Across 23 complete RGB images per adapter, the largest error was two display codes. Both isometric layouts measured 65.289 to 65.334 pixels per axis. Top-down measured 80 pixels.

| Adapter | First top-down contrast | Corrected at distances 4 and 24 | Failed groups after correction |
| --- | ---: | ---: | ---: |
| AMD 1002:164c | 0 | 120, 120 | 0 of 26 |
| WARP 1414:008c | 0 | 120, 120 | 0 of 26 |

The integrated run also passed all four camera targets. Its separate WARP corner shadow probe recovered from 0 to 148. These results apply to the following local SHA-256 values.

| Input or result | SHA-256 |
| --- | --- |
| Unchanged independent test source | `bb98bfcd97c39b8d3f41d73922ef03bb38b34661b36a2c7d4aa8163dc5834b29` |
| Independent executable checked before and after both corrected runs | `0c314360ade9f22130af3d2af10c8dbe83dd12ab23c3bc5d253f0d5254e181c3` |
| Integrated retest log, `camera-shadow.log` | `caa9d881bf7fcbf9e0754b34464a916a226547b4c594c9c35f1816bbc470f1b3` |

## First result

The first integrated log (`camera-first.log`, SHA-256 `5f6d7b64da97ed4f11d60df368e69c9169e439691b5e30070921bdae499245f1`) records the independent check failing on AMD and a separate corner shadow check failing on WARP. Explicit reruns of the independent binary (`60cd4996fe807dae525ce8f26c5faf7cb64083a2d772082a27f7a43803af68be`) reproduced the same single failed group on both adapters. Each reached 213 checks, 61 draws and 112 ID probes. Both isometric views had 120 codes of shadow contrast. Top-down had zero, below the fixed minimum of 60. The exposed patch matched exactly.

The shadow footprint used the screen-up hint as the work-plane normal. Top-down looks along −Y with +Z up, so the absolute dot product was zero and the shadow radius became infinite. The XZ work plane has normal +Y, giving incidence 1 and radius 0.6 × 8 × √(1.5² + 1) = 8.6533 units. This explains both the central and corner shadow losses. The repair passed with the original test and limits.

## Running the checks

```powershell
build/out/Release/test-qa-camera-render.exe --amd
build/out/Release/test-qa-camera-render.exe --warp
```

Each explicit option fails when its requested device is unavailable. The test prints the adapter vendor and device IDs. `--hardware` accepts the default hardware adapter. Only the no-argument smoke run permits WARP fallback. Reproduction requires the integrated renderer with its corresponding compiled shaders.

## Geometry

The independent reference uses a target at (2, −1, 3) and a vertical span of 8 on a 384 × 256 viewport. A point displaced by **q** from the target maps to (192 + 32 **q**·**right**, 128 − 32 **q**·**up**). No renderer or engine camera math supplies the expected coordinates. These are pixel-center coordinates measured from the top left for 2.5-unit positive axis steps.

| View | X | Y | Z |
| --- | --- | --- | --- |
| 3D isometric | 248.57, 160.66 | 192, 62.68 | 248.57, 95.34 |
| 2.5D isometric | 248.57, 95.34 | 135.43, 95.34 | 192, 193.32 |
| 3D top-down | 272, 128 | coincides with the target | 192, 48 |

The 3D isometric camera looks along (−1, −1, 1)/√3 with +Y up. The 2.5D camera looks along (1, 1, 1)/√3 with −Z as the up hint. Its screen right and up vectors are (1, −1, 0)/√2 and (1, 1, −2)/√6. A separate yellow marker 2.5 units toward the foreground along −Z must land above the target at (192, 62.68), with ID 90005. The camera-facing card in this view uses pitch −35.26438968°, yaw 45° and roll −60°.

Each isometric axis should span 80√(2/3) = 65.32 pixels. Top-down looks along −Y with +Z up. Its two visible axes should span 80 pixels. Colored cube centroids must fall within 0.75 pixel of the prediction, and the spread in measured axis lengths must stay within one pixel.

* An offset 2 × 1 card must cover exactly 64 × 32 pixels at depths 4 and 16. Changing the stored orbit, distance and FOV leaves that footprint intact. Doubling span halves both lengths. A Free 90° perspective control shrinks to 16 × 8 at depth 16. Unsupported view selections retain the legacy projection in Flat and Layered.
* Both submission orders must preserve the nearer color and ID 2147483647, the exposed farther rim and empty background. Separate probes bracket the 0.025 and 4000 clipping planes, including a point behind the eye. Every sampled ID must match.

## Light and depth

Full-frame RGB checks allow three display codes per channel for intermediate floating-point storage and final conversion. Clean uses sRGB transfer. Realistic applies the engine's filmic curve first.

* White cards against black fog follow exp(−0.17 × depth), giving codes 189 and 150 at depths 4 and 7. Free mode retains the longer radial path for off-axis rays.
* A white metal plane at unit roughness and normal incidence gives 2/(4π) under a white sun of intensity 2. With the sun off and unit ambient, the analytic sky reflected along the reverse viewing direction gives RGB (219, 222, 226) in 3D isometric, (96, 91, 103) in 2.5D isometric and (184, 194, 208) in top-down. The revised 2.5D reflection points toward (−1, −1, −1)/√3, outside the bright lobe. These values must hold across the panel at stored distances 4 and 30.
* A point light sits 0.7 units above a 267 × 169 panel at tile junction (256, 160). For distance d the scalar response is 0.3 × (0.7/d) × 1.3 × max(0, 1 − (d/1.6)⁴)² / d². The reference illuminates 576 partial-tile pixels above 0.025. The grid must use fewer than all 187 tiles and the full image must match at both camera distances.
* A blocker one unit above the receiver under a 45° sun must cast a shadow 32 pixels left. Every point in a 7 × 7 patch must darken by at least 60 green codes. The opposite patch must stay within three codes of 183 across the distance and FOV changes.

These checks address sampled camera poses and the built-in analytic sky. They exclude editor gestures, camera track interpolation, imported HDR backgrounds, transparency ordering and cinematic screen-space occlusion.
