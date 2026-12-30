# Camera views

The menu beside **Maximize viewport** changes the scene camera. The same choices appear under **Scene camera** in the inspector and in command search (**Ctrl + P**). A camera is part of the scene. Save the file to use the framing in the player and exports. Changing the view leaves geometry, art style, lighting settings and the physics world intact.

| Dimension | Camera choices | Editing plane |
| --- | --- | --- |
| 2D | Existing orthographic camera | XY |
| 2.5D | Perspective, Isometric | XY, with independent layer depth |
| 3D | Perspective, Isometric, Top-down | XZ, with Y as height |

In **Perspective**, distant objects appear smaller. **Isometric** uses an orthographic lens with equal projected scale along the three world axes. In 3D, positive X runs down and right, positive Z runs up and right, and positive Y goes up. In 2.5D, positive X runs up and right, positive Y runs up and left, and a foreground layer at more negative Z rises above the XY plane. **Top-down** looks straight down the negative Y axis with positive X to the right and positive Z up. Height still affects visibility, shadows and collisions.

## Navigation

- Right or middle drag pans a fixed view. Scroll to zoom around the cursor. **View span (m)** is the height of the image in metres. The width follows from the viewport aspect ratio. In Perspective, the wheel moves the camera and the numeric control sets the vertical field of view.
- Press **W** and drag the center to move objects across the ground in 3D or along their current layer in 2.5D. In 3D hold **Shift** to change height. Use the visible axis handles or enter exact coordinates in the inspector. Axes aligned with the viewing direction disappear from the gizmo.
- **F** centers the selection. **Ctrl + Z** undoes a view change in the scene editor. **Reset camera** restores the dimension's initial camera and lens.
- The editor matches the visible height at the target when switching out of Perspective. The stored orbit moves with the target. Returning to Perspective restores the orbit angle and adjusts the distance if you changed the span. For a hand-authored vertical eye without a usable horizontal direction, the editor supplies the dimension's default orbit angle around the current target. The normal span range is 0.01 to 10,000 metres. Interactive perspective zoom ranges from 0.08 to 3,500 metres.

Changing dimensions resets a free base camera. A named camera or key remains stored if you temporarily choose an incompatible dimension. That pose uses the dimension's free projection until you return to a supported dimension. For a hand-authored pose that looks edge-on at the work plane, use **Reset camera** or adjust the stored position.

For steep perspective shots, the renderer and editor use world +Y as the up reference through the entire valid orbit. A named view stored in an incompatible dimension can retain a vertically aligned eye. When necessary, its fallback uses +Z to construct a valid basis. Use Top-down for a precisely vertical view in 3D.

## Cinematics

See [aperture and focus](lens.md) for depth of field, focus pulls and the relationship between shutter times and lens views.

Choose **Cinematic**, select **Scene camera**, set the playhead and choose the view. Press **K** to store the pose before scrubbing. Use **Shift + K** for an explicit cut. A change of view between keys is always a cut. The earlier framing holds until the incoming key's time. Keys in the same view can interpolate the target, lens and stored position. The rose diamond marks an incoming cut.

## Working from scripts

```powershell
.\meridian-cli.exe new 3D --view isometric --out layout.meridian
.\meridian-cli.exe inspect layout.meridian
.\meridian-cli.exe render layout.meridian --view topDown --out overhead.png
.\MeridianPlayer.exe layout.meridian --view topDown --ticks 0 --snapshot verify.png
```

These commands start with an empty scene. Choose fresh output names. For a populated project, use the same render and player commands with its file. The [CLI](automation.md) and [player](player.md) accept the case-sensitive values `free`, `isometric` and `topDown`. The scene property is `camera.view`. Camera keys have their own `camera.view`. Version 1 files with no view use `free`. Compact saves can omit that default, and `inspect` expands it.

An explicit `--view` for a render, movie or player session changes every camera pose in memory. It preserves existing cut boundaries and the stored span, field of view, target and eye. Use the editor to match apparent height automatically. The command rejects unsupported dimensions and a switch to `free` if a stored eye has no usable horizontal direction. A named pose uses eye-to-target distance for depth and the saved span for magnification. The visible depth range is 0.025 to 4,000 metres.

See the [projection reference](qa-camera.md), [renderer checks](qa-camera-render.md) and [editor checks](qa-camera-editor.md).
