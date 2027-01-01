# Lighting and surfaces

Open [the three-light setup](checks/lighting.meridian) to compare a matte receiver, metal and pigmented gloss under identical illumination. [The studio](checks/studio.meridian) isolates a single directional shadow, a local fill, eight roughness settings, contact detail and neutral gray. Neither setup requires external assets.

## Authoring

1. In a perspective view, add a point or spot light. A spotlight faces its local positive Z axis. Adjust the transform and inner and outer half angles in degrees. A hidden lamp still illuminates the scene.
2. Set range for the outer cutoff and radius to soften the intensity singularity at the source. Radius is not an area light or a penumbra control. A point source can generate hard shadows in every direction.
3. Tune the environment separately. The sun has direction, intensity and color. The ambient term scales approximate diffuse and glossy light from the built-in sky or a [Radiance HDR file](radiance.md). Choose [Realistic or Cinematic](prefilter.md) for this lighting model. The sky can illuminate objects with its background hidden.
4. Assign a shared surface to edit instances together. Color and emissive maps are sampled in sRGB. Normal and packed occlusion, roughness and metallic maps are data. A texture can be used in both roles, with separate views. Alpha may be opaque, cut out or blended. An alpha cutout rejected by the shader also leaves the ID target unchanged.
5. Fog blends in scene-linear color with transmission `exp(-density × distance)`. The bloom threshold is the brightest linear RGB channel before camera exposure. A value of zero for bloom intensity releases all effect surfaces. The 2D view is unlit. Its temporary perspective lighting preview leaves the scene and camera keys unchanged.

## Sun diameter

Open **Scene camera** in a 2.5D or 3D scene. Choose **Realistic** or **Cinematic**, enable **Cast shadows** and adjust **Sun diameter**. Try 0.53° for a daylight study. Raise an object off a light-colored floor and watch the edge become softer as the shadow moves away from the object. A nearby contact can stay sharp even at 5°. The control changes the directional shadow, leaving sky, direct-light intensity, highlights and the point and spot lights alone.

The scene stores the **full** angle in degrees as `environment.sunDiameter`. Values range from 0 to 5 inclusive. Missing or zero uses the original 3 × 3 filter. The editor omits zero on save and retains a nonzero value when switching to a style that ignores it. For the exact machine-readable limits, use `meridian-cli schema` and read `sunDiameter`.

The filter estimates the penumbra radius as the blocker distance along the light direction multiplied by the tangent of half the angle. It reuses the existing shadow map. Where a wider filter can contribute, 13 depth probes estimate blocker distance and a fixed 24-point disk measures visibility. A smooth transition between 1.75 and 2.75 shadow texels limits discontinuities near contact. Receivers outside the projected casters and their filter margins skip the search.

The radius is limited to 24 shadow texels and shrinks near the map border. At long distances a thin caster can fall between probes, overlapping objects can return a shared depth estimate, and wide edges can show bands. Increasing output resolution does not change the number of samples or the size of the shadow map. Use 0° to check the original silhouette or reduce GPU cost.

## Cinematic contact shading

In 2.5D and 3D, **Cinematic** estimates how much of the environment is blocked near opaque surfaces and cutouts. To see what it contributes, turn off **Cast shadows**, keep **Ambient** above zero and move a box just above a lit plane. Lower **Ambient** to zero to disable the effect. The directional and local lights still have their own shadow controls.

The renderer stores the diffuse and reflected environment light reaching each visible surface after material occlusion and fog transmission. It estimates nearby occlusion from the current view's depth and subtracts up to 48% of that stored contribution. This preserves emission, unlit artwork, direct lighting and fog color up to HDR rounding. An opaque unlit object can still block light on the floor. Alpha-blended layers draw afterward. Use a cutout material when the solid parts should write contact depth.

Twelve depth samples cover three distances in four quadrants. Each pixel can share estimates with the two adjacent pixels in its raster quad. A depth difference of four centimetres or more prevents that sharing. The small screen-space neighborhood cannot see hidden or offscreen geometry. Thin objects, isolated edges and motion at reduced internal resolution can still show bands. This is a local approximation to ambient occlusion.

The contact pass draws a triangle at the far plane with a greater-than test against the read-only scene depth. Empty background pixels fail this test before the pixel shader runs. The same texture supplies the depth samples. This adds no second depth image. See the [contact quality and timing checks](qa-contact.md).

Run [the matched lighting check](../tools/check-contact.py) with a 0.14 command launcher, the new command launcher, an unused output directory and either `--hardware` or `--warp`. It saves paired studio renders, step heights, edge profiles and a machine-readable report. The [independent renderer checks](../tests/qa-contact.cpp) also cover mixed lighting, color preservation, transparency, focus, bloom and render target use.

## Cost controls

For distance `d`, radius `a` and range `R`, punctual attenuation is `max(0, 1 - (d/R)^4)^2 / max(d², a²)`. A spot uses a smooth interpolation between the outer and inner cone cosines. Source intensity is a relative renderer control. No photometric calibration to real fixtures is assumed.

The CPU projects a conservative box for each of up to 128 enabled local lights. Each 16 × 16 tile stores four 32-bit words. The shader visits set bits then checks the actual distance and cone. A volume crossing the eye plane can touch every tile. The map costs `16 × ceil(width/16) × ceil(height/16)` bytes at internal resolution. It is released if no local light is visible.

Shadow requests are ranked by distance to the eye, then by ID. Sixteen faces are available. A spot costs one and a point costs six. If an entire request cannot fit, the light stays on without its shadows. Objects outside the camera view can still cast. Local faces use 256², 512² or 768² depth texels depending on style, with comparisons clamped inside the atlas cell. The sun uses a separate 1024², 2048² or 3072² map. The [slope correction](shading.md) applies to the sun. Thin geometry at grazing angles, local shadow acne and visible edges of the finite maps remain possible.

Color, depth, IDs, indirect lighting and the [exposure accumulator](exposure.md#gpu-work-and-storage) share a 96 MiB working budget. The flat 2D pass paints in layer order and releases the depth texture unless an enabled imported model needs it for its own parts. The retro modes use 16-bit floats for all four color channels and explicit final byte rounding. Other modes use packed unsigned R11G11B10 floats. Single-view Cinematic contact adds four bytes per internal pixel. Sampled Cinematic exports use that space in place of the pick buffer.

In 2.5D and 3D outside the retro modes, enabled bloom uses at most six half-resolution levels rounded up, terminating at 1 × 1. The first pass removes the threshold while preserving hue. Coarser levels are blended back with weight 0.68, leaving 0.32 at the finer level. A uniform signal has unit filter gain before intensity. The output transform is performed once after this composition. Bloom does not change picking.

## Renderer telemetry

| Last-frame field | Meaning |
| --- | --- |
| `draws`, `visible`, `culled`, `triangles` | Main geometry submissions, entity counts and submitted triangles before rasterization |
| `shadowDraws`, `shadowSize` | Sun draws and edge length in pixels |
| `localLights`, `culledLights`, `lightTileReferences` | Sources considered, rejected sources and total set bits in the light tiles |
| `shadowFaces`, `shadowFaceDraws`, `unshadowedByBudget` | Assigned local faces, submissions to those faces, and skipped requests |
| `lightGridBytes`, `shadowAtlasBytes` | Logical local tile and depth-map storage |
| `bloomPasses`, `bloomBytes` | Effect passes and retained level payload |
| `exposureSamples`, `accumulationBytes` | Scene samples in this exposure and the single RGBA32F surface used to [average them](exposure.md). A sharp image uses zero accumulation bytes |
| `targetBytes` | Color, ID, depth, indirect light, final output, both shadow maps, bloom and exposure accumulation combined. Avoid adding the individual counters again |
| `uploadBytes`, `animatedBytes`, `posesEvaluated` | Instance stream bytes, animated vertex uploads and pose sampling calls |
| `assetBytes`, `rigBytes`, `skyBytes` | Tracked asset payload and specific rig and environment counters. These can overlap |
| `assetLoads`, `mapLoads`, `skyLoads`, `materialUpdates` | Resource work in this frame, useful for checking repeated draws and invalidations |

These counts exclude driver overhead, allocator padding, application undo data, encoder work surfaces and transient export readback. Check actual device memory separately.

## Reproduce

From PowerShell in a fresh build with no existing output file, run the rendering command and the tests below.

```powershell
.\bin\meridian-cli.exe render docs/checks/lighting.meridian --width 1280 --height 720 --time 0 --out light-study.png
ctest --test-dir build -C Release -R "lighting|lights|shading|bloom|sky|prefilter" --output-on-failure
```

Independent probes cover [tile boundaries](qa-lights.md), [bloom edges](qa-bloom.md), [neutrality](qa-shading.md) and [image-based lighting](qa-sky.md).
