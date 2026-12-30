# Independent shutter checks

**The 0.7 development build passed on AMD and WARP, including the shader retest.** Each run of `tests/qa-exposure.cpp` completed 251 checks in 42 valid exposures with zero failed groups. The fixtures use native D3D11 readback of synthetic planes at 192 × 128. No external artwork is required.

```powershell
build/out/Release/test-qa-exposure.exe --amd
build/out/Release/test-qa-exposure.exe --warp
```

The named modes require their specified adapters. The executable prints the adapter IDs. `--hardware` uses default hardware. Only an unqualified smoke run permits a software fallback.

## Results and retest

The first build emitted FXC warning X4000 in `filteredColor`. After the shader revision and relink, the same tests ran on both adapters. Each retest transcript matched the corresponding first transcript byte for byte. This comparison covers the reported measurements. The logs do not contain the entire image buffers.

| Adapter | Mean error at 1 sample | Mean error at 32 samples | Improvement | White-pixel area at 32 | Peak silhouette error |
| --- | ---: | ---: | ---: | ---: | ---: |
| AMD 1002:164c | 0.333248 | 0.009599 | 34.72× | 7.98895 | 1 code |
| WARP 1414:008c | 0.333248 | 0.009865 | 33.78× | 7.99746 | 0 codes |

The silhouette at eight samples matched the raster prediction exactly on both devices, including four columns affected by subpixel snapping. The 32-sample outputs were within one code of each other. The slightly smaller AMD error reflects a rounding difference on this input. It does not establish a device accuracy ranking.

Both devices matched the reference RGB values exactly for the transparent layer, HDR pulses, bloom tests, palettes, moving ink and the two sides of the cut. Each produced 137 contact pixels with at least eight codes of contrast. The largest contact-composite discrepancy was one code.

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

Two moving features must be resolved at each instant. For the four-sample Cartoon exposure, the white bar starts at pixel columns 83, 89, 95 and 101. The reference colors the inner and outer border on each side at each time, adds those colors in linear light and checks all three channels of the center row within two codes.

In Cinematic, two plates radiate the same 0.375 units. One plate occupies the center at the first instant and exits at the second. At least ten pixels must show an eight-code contact shadow in the separate sharp frames. Inverting their filmic and sRGB curves, averaging and applying the display transform again predicts the combined frame within two green codes. This tests when occlusion is applied. It does not establish the physical accuracy of the screen-space occlusion model.

## Time, state and scope

* Midpoints respect the start, end, explicit camera and object cuts, an implicit camera-view transition and an ignored cut on a disabled object. The incoming shot owns the exact boundary. The two sides of an object cut must stay completely white and black. Equivalent camera and object translations must match byte for byte.
* After multiple samples, zero angle and one sample must restore the original sharp image and pick ID across all six styles. Multi-sample frames must return no pick ID. An invalid last timestamp must leave the prior readback and scratch pose intact and permit an identical subsequent exposure.
* Accounting includes one 16-byte RGBA32F accumulator per pixel at the smaller internal and output dimensions. A single sample requires none. The combined internal color, ID, depth and accumulator must remain within 96 MiB. These small scenes exercise ordinary, reduced and supersampled resolutions, without stressing the allocation limit.

This suite measures renderer output before encoding. It does not certify movie timestamps, audio sync, editor controls, large allocation failures, performance or animated GLB skinning.
