# Isometric and top-down rendering

Use **Isometric** to keep parallel edges parallel and give equal lengths on the three world axes the same apparent scale. In 2.5D the XY work plane forms a diamond. Moving a layer toward the foreground along −Z raises it on the screen. In 3D, Y stays upright and the XZ ground forms the diamond. **Top Down** looks straight down the world Y axis in 3D, with +Z at the top of the image.

Set **span** to the full vertical height of the view in world units. A smaller span zooms in. A larger span shows more of the scene. The horizontal width is span times the output aspect ratio. For a square surface facing the camera, one world unit covers `output height / span` pixels at every visible depth.

```cpp
scene.dimension = meridian::Dimension::Space;
scene.camera.view = meridian::CameraView::Isometric;
scene.camera.target = {0, 1, 0};
scene.camera.span = 12;
renderer.draw(scene, 1280, 720, false);
```

The camera keeps its authored eye and field of view. The renderer uses the distance between that eye and the target to place the effective eye on the chosen axis. Switching to **Free** restores a valid authored orbit and perspective lens. A fixed camera may store an eye directly above or below its target. An explicit Free override checks both the scene camera and every camera key. If the horizontal eye-to-target distance is 0.0001 units or less, offset the authored eye in X or Z before applying the override.

Moving closer in a fixed view changes clipping and fog while leaving magnification unchanged. The near and far planes are 0.025 and 4,000 world units from the effective eye. A point behind the camera or outside this interval is invisible.

Flat scenes retain their existing orthographic projection, XY grid and authored drawing order. A 2.5D scene with a stored Top Down setting renders as Free. Changing the dimension preserves the stored setting. The renderer uses the camera supplied in the scene for that frame, so a viewport, a sampled cinematic frame and the player share the same projection code.

For a cinematic zoom, keep consecutive keys in the same view and change span. Animate the target to pan. A change of view between adjacent keys holds the earlier camera until the incoming key, then cuts to the new projection. An explicit cut does the same between keys of the same view.

## Projection and selection

For a point relative to the target, let its world coordinates be `(X,Y,Z)`. The table gives the horizontal and upward screen displacements in world units. The last column gives the forward ray.

| View | Right | Up | Forward |
| --- | --- | --- | --- |
| 2.5D isometric | `(X − Y) / √2` | `(X + Y − 2Z) / √6` | `(+1, +1, +1) / √3` |
| 3D isometric | `(X + Z) / √2` | `(−X + 2Y + Z) / √6` | `(−1, −1, +1) / √3` |
| 3D top down | `X` | `Z` | `(0, −1, 0)` |

The view matrix uses the fixed basis directly. A subtraction between two nearby positions at large coordinates could otherwise skew the direction. Static bounds, animated bounds, local light tiles, mesh rasterization and the object ID buffer use the same view-projection matrix. The ID readback uses normalized top-left screen coordinates. Ordinary depth testing stays active in 2.5D and 3D. Blended parts sort from far to near along the effective camera axis. As with perspective rendering, intersecting translucent surfaces can exceed the accuracy of center-based ordering.

The CPU keeps geometry that crosses a clipping plane. For fixed cameras its extra near and far plane tolerance is `10⁻⁷` of the depth interval, about 0.0004 world units. The larger legacy tolerance would admit fully clipped objects as far as 0.04 units outside the interval. Screen side planes, shadow views, Free and Flat retain their previous tolerances.

## Light, depth and shadows

- Fixed views use parallel rays. The vector toward the viewer is the negative forward direction everywhere on a surface. A visible HDR panorama samples the same direction across the background. Reflection directions still vary with surface normals.
- Orthographic device depth is linear. For device value `z`, the renderer recovers axial distance as `(z − P43) / P33` using the projection matrix. Fog transmission is `exp(−density × distance)`. A front-facing plane at a single depth receives uniform fog.
- Cinematic contact shading reconstructs view X and Y without multiplying them by depth. Its sample radius scales with world units per pixel. Moving a fixed eye along the viewing axis preserves the footprint. The grid intersects the same parallel rays with XY in 2.5D or XZ in 3D, and clips to the lens range.
- The sun shadow map covers the work plane through the target. If `h` is half the span, `a` is the aspect ratio and `c` is the absolute dot product of forward with the plane normal, the footprint half-diagonal is `h × √(a² + 1/c²)`. The shadow map half-width is 1.2 times that distance. Snapping the light-space origin to whole texels reduces shimmer during pans. Even on the smallest map, the maximum normalized corner extent including a half-texel snap is `1/1.2 + 1/1024 ≈ 0.83431`, inside the filter's edge fade at 0.84. Objects far above or below that plane can still leave the finite shadow volume.
- Local lights retain the existing 16-face shadow budget. Distance priority uses the effective eye. Each point light takes six faces and each spotlight takes one. Projection changes add one 16-byte frame constant and reuse the existing render targets and passes.

## Reproduction

After building the Windows tests, run `build\out\Release\test-camera-render.exe`. It uses the Direct3D WARP software renderer by default. Pass `--hardware` to require a hardware adapter. Pass `--capture cameras.png` with an unused output name to save three rendered calibration panels in the order shown above. The panels use the same primitive and material samples, arranged on the work plane for each dimension.

The suite checks all six art styles, screen orientation, clipping, selection, translucent ordering, grid axes, fog, metallic response, cinematic contact shading, shadow coverage while zoomed out, shadow alignment during a one-pixel pan, local light allocation and return to the existing Free and Flat paths. It reads pixels and object IDs directly from the native renderer. These checks do not exercise editor gestures or installed-player startup.

## Windows results on 2026-12-30

The first run lost the Top Down sun shadow in both test suites. The code used the screen-up vector (+Z) in the footprint calculation. Its dot product with the vertical ray was zero. Using the XZ plane normal (+Y) restored a finite radius. The first 2.5D capture also showed objects hanging beneath the platform. Changing the 2.5D basis raised foreground objects without moving the XY diamond. A pixel comparison on each adapter found 57,680 changed pixels in the 2.5D panel and none in either 3D panel.

With the revised basis, CTest ran the `camera-render` suite once on WARP and passed 413 checks. The separate `qa-camera-render` CTest ran once on AMD Radeon graphics and passed 221 checks. Explicit runs of both suites on both adapters gave the following results. The 419 count includes the same 413 rendering checks plus six readback and scene-content checks for the optional capture.

| Native probe | Result on each adapter |
| --- | --- |
| Rendering suite with capture | 419 checks passed |
| [Independent suite](qa-camera-render.md) | 221 checks passed across 62 draws and 117 ID probes. Peak analytical RGB error was two display codes. |
| Corner contrast with shadows enabled | 181 red-channel codes in each isometric view and 148 in Top Down |
| Four depth-boundary probes in each view | Two visible and two culled, including a retained near-plane intersection |
| Uniform fog and normal-incidence metal | 149 and 216 red-channel codes, compared with nominal 149 and 217 |
| Cinematic contact shading | 1,907 receiver pixels darkened by at least two codes. Peak difference was 20. Moving the eye from 12 to 120 units changed no measured red value. |
| One-pixel camera pan | Zero red-channel drift at matched world samples, including 254 filtered shadow samples |

The separate 1,212 × 360 calibration images differed between adapters. Four of 436,320 pixels differed by more than two codes in at least one channel, two in each isometric panel. The maximum was 46 on the platform edges. Top Down differed by at most one code. The root mean square difference over all RGB values was 0.166 on the 0–255 scale.
