# Spatial sampling for exports

Start at **1** for a sharp pixel grid. Try **4** for stair-stepped edges and **8** or **16** for narrow details. Compare a crop at the final output size before exporting a long sequence. Each setting uses that many positions inside one internal render pixel.

```powershell
meridian-cli render study.meridian --time 0.5 --spatial-samples 8 --out edge.png
meridian-cli movie study.meridian --fps 24 --spatial-samples 4 --samples 2 --lens-samples 4 --out study.mp4
```

Use a new output path. Both commands accept `--spatial-samples` once. Omitting it uses one centered sample. `meridian-cli schema` reports the choices, default, units and view limit under `spatialSamples`. This is an export option. It leaves the scene and its camera settings intact.

## What changes

At one moment and one lens position, Meridian draws the scene at fixed offsets in the pixel. A partly covered edge contributes in proportion to the number of samples it covers. The renderer averages in linear light before bloom, display mapping and palette conversion. The pattern repeats from pixel to pixel and frame to frame.

**Thin features can still disappear.** A 45° stripe through pixel centers can pass between every sample. In ideal geometry a stripe 1/8 of an internal pixel wide at this alignment misses the 4- and 8-sample patterns. At 1/16 of a pixel it can miss even the 16-sample pattern. A single center sample fills those pixels instead. Neither result captures the exact area. If the line matters, make it wider or increase the internal resolution.

**Pixel art.** Pixel16 and Pixel32 still use their palettes. A covered fraction can select an intermediate palette level, softening a deliberately sharp step. Leave spatial sampling at 1 to preserve center sampling. When rendering below output resolution, each internal pixel can cover several output pixels.

## Combining samples

| Option | What varies |
| --- | --- |
| `--spatial-samples` | Position within an internal pixel |
| [`--samples` and `--shutter`](shutter.md) | Time within the exposure |
| [`--lens-samples`](lens.md) | Position on an open perspective pupil |

Spatial sampling alone needs no frame rate. For a still, `--fps` requires `--samples` or `--shutter`. A zero-degree shutter reduces the exposure to one time. A sharp or orthographic camera uses one pupil position.

The limit is **256 raster views per output frame**. Planning checks the whole camera track, including an aperture that opens later. With a pupil open throughout, 8 times × 8 pupil positions × 4 spatial samples reaches the limit. If a request exceeds it, reduce one of the active counts. Each time contributes equally even when pupil counts differ.

The JSON report's `spatialSamples` is the requested count. `sampleFrames` totals exposure times across the export. `renderedViews` totals actual raster views. Under `lastFrame`, `exposureSamples` counts times, `lensSamples` reports the largest active pupil count, `spatialSamples` counts positions per pixel and `exposureViews` reports the frame's actual view count. For two times with one and four pupil positions and four spatial samples, the frame uses `(1 + 4) × 4 = 20` views.
