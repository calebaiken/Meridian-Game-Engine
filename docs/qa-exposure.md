# Independent shutter checks

The [shutter suite](../tests/qa-exposure.cpp) uses native D3D11 readback of synthetic planes at 192 × 128. No external artwork is required. The [0.15 contact controls](#cinematic-contact-controls-for-015) separate changes in environment lighting from emission.

```powershell
build/out/Release/test-qa-exposure.exe --amd
build/out/Release/test-qa-exposure.exe --warp
```

The named modes require their specified adapters. The executable prints the adapter IDs. `--hardware` uses default hardware. Only an unqualified smoke run permits a software fallback.

## Historical results and retest for 0.7

Each run of the 0.7 development build completed 251 checks in 42 valid exposures with zero failed groups. The measurements and hashes below belong to that earlier suite.

The first build emitted FXC warning X4000 in `filteredColor`. After the shader revision and relink, the same tests ran on both adapters. Each retest transcript matched the corresponding first transcript byte for byte. This comparison covers the reported measurements. The logs do not contain the entire image buffers.

| Adapter | Mean error at 1 sample | Mean error at 32 samples | Improvement | White-pixel area at 32 | Peak silhouette error |
| --- | ---: | ---: | ---: | ---: | ---: |
| AMD 1002:164c | 0.333248 | 0.009599 | 34.72× | 7.98895 | 1 code |
| WARP 1414:008c | 0.333248 | 0.009865 | 33.78× | 7.99746 | 0 codes |

The silhouette at eight samples matched the raster prediction exactly on both devices, including four columns affected by subpixel snapping. The 32-sample outputs were within one code of each other. The slightly smaller AMD error reflects a rounding difference on this input. It does not establish a device accuracy ranking.

Both devices matched the reference RGB values exactly for the transparent layer, HDR pulses, bloom tests, palettes, moving ink and the two sides of the cut. The old contact test counted 137 pixels with at least eight codes of contrast on each device, with a peak composite discrepancy of one code. It expected equal-emission surfaces to darken. That behavior would fail the revised emission control.

| Local evidence | SHA-256 |
| --- | --- |
| Independent test source | `091a1c1046dc47e7c14e21bd6e8811c6485176795a2206a787010f0ec1dc23e3` |
| Executable before and after both first runs | `a3b330379d85d1309fa500c856937bd77f0bbfd4a324e4a0778a19be93503815` |
| Executable before and after both retests | `90bd23c9fe3f9d25fdf5b7a3a58c4f51f83d3d497897937bbc8f59e8f914ef87` |
| `vega-amd-first.log` and `vega-amd-retest.log` | `2edc72e0893473ede95166f7fc76b231d44c3227efc224577775709938a5ef1f` |
| `vega-warp-first.log` and `vega-warp-retest.log` | `021018f15d55fbffdfdf83f5d2645a2f62d9a5287773b161dd94180a0e39a35a` |

## Does a moving edge approach the correct exposure?

An eight-pixel white bar moves across a black plane. The shutter spans 1/48 second at 24 fps and 180°, centered at 0.5 seconds. Two position keys at 0.375 and 0.625 seconds move the projected center from 0 to 192 pixels with cubic smoothstep interpolation. For seconds *t* relative to the shutter center, the path is

```text
x(t) = 96 + 96 (12t − 256t³),   −1/96 ≤ t ≤ 1/96.
```

The bar travels 23.9444 pixels during the shutter. For each pixel center *p*, bisection finds the two crossing times of *p* − 4 and *p* + 4, clamped to the shutter interval. Their difference divided by the duration gives continuous coverage. This calculation uses neither the engine transform sampler nor the exposure planner.

The separate discrete reference computes midpoint coverage, then snaps both edges to 1/256 pixel with left-inclusive, right-exclusive ownership. At eight samples, columns 87, 90, 95 and 98 change coverage. This distinguishes rasterization from temporal integration error. The final measurement decodes the red channel from sRGB back to linear at the center row. The absolute errors over the row are divided by the 32-pixel swept support, including any leakage beyond it.

| Samples | Ideal midpoint error | With edge snapping | Predicted after RGBA8 conversion | Measured AMD | Measured WARP |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0.33325 | 0.33325 | 0.33325 | 0.33325 | 0.33325 |
| 4 | 0.08587 | 0.08587 | 0.08637 | 0.08637 | 0.08637 |
| 8 | 0.04140 | 0.04269 | 0.04324 | 0.04324 | 0.04324 |
| 16 | 0.02088 | 0.02088 | 0.02079 | 0.02079 | 0.02079 |
| 32 | 0.01051 | 0.01051 | 0.00986 | 0.00960 | 0.00986 |

All three channels across eight central rows must match the snapped reference within two display codes. The integrated linear row must stay within 0.10 of eight white pixels. Measured error must decrease for this sample sequence, finish below 0.015 and improve by more than 20×. This last bound applies to this calibrated motion. Arbitrary silhouettes need not converge monotonically.

## Where is light combined?

One of four equal samples contains a plate filling the viewport. The other three contain the underlying field. Uniform readbacks require opaque alpha and a maximum of two display codes of error unless an exact value is specified. The color limits allow for intermediate channel precision and final integer rounding.

| Case | Required observation |
| --- | --- |
| Half-opacity red over green | Linear (0.125, 0.875, 0) becomes RGB (99, 240, 0). |
| Brightness 8 in Realistic and Cinematic | Average 2 enters the filmic curve once, giving code 245. Placing the pulse first or last must produce identical images. |
| Bloom, threshold 0.5, exposure 0.25 | Pulse levels 1 and 4 give codes 71 and 165. Only the latter crosses the threshold after integration. The six-level pyramid reports 11 passes. |
| Pixel16 and Pixel32 | Pulses 83/128 and 109/128 select exact codes 119 and 125 respectively. Quantizing every sample before integration changes those bins. Bloom remains disabled. |

For the four-sample Cartoon exposure, the white bar starts at pixel columns 83, 89, 95 and 101. The reference colors the inner and outer border on each side at each time, adds those colors in linear light and checks all three channels of the center row within two codes.

## Cinematic contact controls for 0.15

The renderer attenuates only the ambient contribution from visible opaque and alpha-tested surfaces in each view, then composites translucent surfaces. It averages the views in linear light before extracting bloom and applying the display transform. A single view follows the same ordering without averaging.

A 2 m square plate sits 0.18 m above the floor at 0.25 s and moves out of view by 0.75 s. Center picks must identify the plate and then the floor. The two sharp images and a two-sample exposure use the same times. Both fixtures have matching surface normals, zero metallic factor, roughness 0.8, no sun and no cast shadows.

| Lighting | Required observation |
| --- | --- |
| Ambient 1, both surfaces at sRGB gray 0.5, no emission | The plate must lower green by at least eight codes at ten or more exposed floor pixels. Exclude its projected footprint and a one-pixel margin, the rectangle [79, 113) × [47, 81). |
| Ambient 0, both surfaces emitting 0.375 linear white | Every RGB channel must stay within one code of the predicted gray level of 191. The sharp plate image and the exposure must each agree with the clear floor within one code, including at the silhouette. |

For each RGB channel, undo sRGB and the filmic curve on the two sharp readbacks, average the recovered radiances and reapply the display transform. The two-sample result must agree within two codes at every pixel. Reversing sample order must produce the same bytes. Alpha must stay opaque.

On 1 January 2027, the revised shutter test passed 283 checks over 47 exposures on each of AMD and WARP. The ambient plate produced 106 and 104 exposed floor pixels with at least eight levels of green contrast, respectively. Both predicted integrated images matched within one code. Equal emission gave zero contrast and zero error.

The [moving step](../tests/exposure.cpp) and [fixed-camera chart](../tests/camera-render.cpp) pair unlit gray controls with ambient-lit receivers. The [lighting and coverage suite](../tests/qa-contact.cpp) separately checks direct lights, mixed illumination, material occlusion, cutouts and a translucent overlay. The moving plates test timing and light separation. They cannot establish the physical accuracy of screen-space occlusion.

## Time, state and scope

* Midpoints respect the start, end, explicit camera and object cuts, an implicit camera-view transition and an ignored cut on a disabled object. The incoming shot owns the exact boundary. The two sides of an object cut must stay completely white and black. Equivalent camera and object translations must match byte for byte.
* After multiple samples, zero angle and one sample must restore the original sharp image and pick ID across all six styles. Multi-sample frames must return no pick ID. An invalid last timestamp must leave the prior readback and scratch pose intact and permit an identical subsequent exposure.
* Check target accounting separately for single and multiple views at ordinary, reduced and supersampled resolutions. These small fixtures do not stress the allocation limit.

This suite measures renderer output before encoding. It does not certify movie timestamps, audio sync, editor controls, large allocation failures, performance or animated GLB skinning.
