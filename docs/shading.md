# Retro color and sun shadow checks

The [studio calibration scene](checks/studio.meridian) exposed two different sources of visible bands. Neutral gray could cross a retro palette boundary in the blue channel alone. With sun shadows enabled, a directly lit gray card also acquired a repeating dark pattern. Each issue has a separate numerical test.

## Equal precision before palette selection

The ordinary scene color target uses R11G11B10_FLOAT. Blue has one fewer mantissa bit than red and green. When the next stage selects 16 or 64 sRGB steps per channel, a small difference in stored values can select adjacent steps. A single step is 17 output codes in Pixel16.

Pixel16 and Pixel32 now render linear scene color to RGBA16_FLOAT. All three components receive the same precision before the existing palette conversion. No desaturation or channel threshold is applied. The output is still RGBA8. Switching styles at the same internal width and height also checks the target format, so a previous frame's surface cannot be reused with the wrong precision.

The final shader converts the selected palette index to a byte explicitly. For `s = 15` or `63` intervals and an sRGB value `c`, the output code is `round(255 × round(s × c) / s)`. The shader writes this integer divided by 255 to the display target. At index 32 of 63 the exact unrounded code is about 129.524. Before the explicit conversion, the tested AMD adapter returned 129 and WARP returned 130. All channels agreed in each result. Six of 126 Pixel32 boundary probes exposed a one-code discrepancy across indices 32, 33 and 53. This smaller rounding difference was separate from the original color shifts.

| Internal storage per pixel | Pixel16 and Pixel32 | Other styles |
| --- | ---: | ---: |
| Scene color | 8 bytes | 4 bytes |
| Object ID | 4 bytes | 4 bytes |
| Depth when a view needs it | 4 bytes | 4 bytes |
| Total in 2D with sprites and primitives | 12 bytes | 8 bytes |
| Total with depth | 16 bytes | 12 bytes |
| Maximum pixels without depth at 96 MiB | 8,388,608 | 12,582,912 |
| Maximum pixels with depth at 96 MiB | 6,291,456 | 8,388,608 |

Flat 2D sprites, planes and convex primitives use layer order. The GPU culls the back faces of solid boxes, spheres and cylinders in this mode. Each silhouette contributes its opacity once. A scene with an enabled drawable GLB uses the depth budget even in 2D. The renderer clears depth at the beginning of each model layer and shares it only between that model's parts. Layers before and after it remain independent. This requires separate draws for adjacent model layers. Ordinary 2.5D and 3D views share depth across the full view.

The renderer retains the existing scale and dimension limits. It checks the product after integer rounding and lowers the longer dimension if rounding would exceed the limit. `RenderStats::targetBytes` adds the output, internal targets, sun map, local shadow atlas and bloom levels once each. This counts logical texture payload, excluding row alignment, driver allocations and staging resources.

At 1,280 × 720 and default render scale, the precision change costs an additional 230,400 bytes for Pixel16 and 921,600 bytes for Pixel32. Other styles keep their previous color size.

## Shadow comparisons on a tilted plane

The sun uses an orthographic depth map. The original nine comparison lookups used the same center depth at every offset. A receiver tilted relative to the light can change depth by more than the original bias across this footprint. Some taps then classify the surface itself as an occluder. A large uniform depth offset can hide the ripple at the cost of losing shadows close to their casters.

The pixel shader projects the receiver position to light coordinates `p` and uses screen derivatives to form a geometric plane normal `q = cross(ddx(p), ddy(p))`. On this plane the slope in map UV space is

```text
dz/du = −2 q.x / q.z
dz/dv =  2 q.y / q.z
```

The factor of two comes from mapping the light camera's projected interval [−1, 1] to [0, 1]. The vertical texture axis is reversed. This calculation uses surface positions, so changing the shading normal in a normal map does not move the depth comparison plane.

The shader bounds the sum of the absolute UV slopes at six and protects the denominator near zero. It divides by the map dimensions to get the depth gradient `g` per texel. Each tap at texel offset `δ` compares against `p.z + dot(g, δ)` with a small residual margin. The existing nine taps, 1.22-texel spacing and edge fade stay unchanged.

Each hardware bilinear lookup compares four neighboring depths against one reference. A neighbor can be up to one texel away on either axis. The maximum plane depth excursion is bounded by `|g.x| + |g.y|`. The sun rasterizer already applies a slope factor of 1.1 and clamps its depth bias at 0.001. The shader credits at most one copy of the larger slope component and leaves a small safety margin for rounding.

```text
margin = |g.x| + |g.y| − min(0.001, max(|g.x|, |g.y|)) + 0.000008
```

This bound applies to planar receivers within the slope limit. At extreme grazing angles, very thin geometry, degenerate projections or a discontinuity, a single plane can be an imperfect approximation. The separate perspective point and spot shadow atlas uses its own bias.

## Hardware and software tests

Run the following after building the Release target.

```powershell
.\build\out\Release\test-shading.exe --budget
.\build\out\Release\test-shading.exe --warp
```

The first command attempts hardware and prints the selected driver. The extra budget case allocates nearly 96 MiB of internal textures plus the output and readback. The second command explicitly uses D3D11 WARP.

The December 29, 2026 build at 07:44:47 UTC passed 202 checks on hardware with the optional budget case and 200 on WARP. The [test source](../tests/shading.cpp) uses generated panels and compares the same scene with shadows toggled.

| Measurement | Hardware | WARP |
| --- | ---: | ---: |
| Unequal channels across four neutral ramps | 0 / 131,072 | 0 / 131,072 |
| Ramp pixels outside the nearest-byte palette | 0 / 131,072 | 0 / 131,072 |
| Different unoccluded pixels across four styles and three light directions | 0 / 270,336 | 0 / 270,336 |
| Smallest red-channel contrast inside a predicted nearby shadow | 85 | 85 |
| Internal dimensions at a rounding boundary | 2,914 × 2,878 | Optional test omitted |

The blocker is a parallel plane 4 cm above the receiver. At a 45° sun angle, its shadow extends 4 cm beyond the visible edge. The camera projects that interval to 5.05 output pixels. Samples 2.5 pixels past the edge had to darken by more than 20 red codes and samples 11.5 pixels past it had to remain unchanged. This guards against a blanket bias that merely suppresses shadows.

The independent 07:45:14 UTC executable passed 439 assertions on each driver, including exact display codes on both sides of the palette boundaries. All 378 gray probes matched on each driver. The smallest measured green-channel contrast was 86 codes on the rotated receiver and 48 on the studio floor.

## Studio reference

The calibration uses the same view, lighting and geometry in all four styles. At 1,280 × 720, column indices 452 through 491 and row indices 112 through 299 lie inside the gray card with 40% linear reflectance. There is no occluder in front of this patch. We count a pixel if any display channel changes when the sun shadow map is enabled. Comparison is within each style so intended differences in lighting and grading stay intact.

| Style | Changed pixels before | Changed pixels after | Largest code change before | Largest code change after |
| --- | ---: | ---: | ---: | ---: |
| Pixel16 | 1,760 | 0 | 17 | 0 |
| Pixel32 | 7,520 | 0 | 12 | 0 |
| Realistic | 7,520 | 0 | 9 | 0 |
| Cinematic | 7,513 | 0 | 5 | 0 |

The whole-image retro check samples one output pixel per internal pixel, starting at the upper left. The gray materials and white lights should give identical red, green and blue values. With shadows enabled, the original Pixel16 result had 484 unequal samples out of 57,600. Pixel32 had 10,784 out of 230,400. With shadows disabled the counts were 226 and 12,705. All four counts fell to zero after changing the scene color format.

These comparisons used local AMD Radeon graphics captures of the studio scene on December 29, 2026. The final 07:47:20 UTC Release CLI reproduced the corrected studio results after the explicit palette conversion. A separate export of the 126 Pixel32 boundary samples showed zero code discrepancies on both AMD hardware and WARP. The [independent shading checks](qa-shading.md) cover both palette presets, a rotated receiver, the studio card and cast shadows on the floor.
