# Crossfade two GLB clips

Use one transition per [linked model](rigging.md). Run `meridian-cli inspect-model pair.glb` and check the zero-based indices and durations in `clips`. Both clips come from that GLB. A re-export can change their order.

This scene starts clip 0 immediately. At scene time 0.5 s it starts mixing in clip 1, beginning 0.125 s into that clip. The transition ends at 1 s.

```json
{
  "version": 1,
  "duration": 3,
  "entities": [{
    "id": 17, "shape": "model", "path": "pair.glb",
    "animation": {
      "clip": 0, "speed": 1, "offset": 0, "loop": false,
      "nextClip": 1, "transitionStart": 0.5, "transitionDuration": 0.5, "nextOffset": 0.125
    }
  }]
}
```

Save this as `pair.meridian` beside a two-clip `pair.glb`. Render the midpoint to a new file with `meridian-cli render pair.meridian --time 0.75 --out middle.png`. At that instant the two local times are 0.75 s and 0.375 s and each clip contributes half. `inspect-model --clip` samples just one imported clip.

## Timing

| Animation field | Default | Allowed values |
| --- | --- | --- |
| `nextClip` | −1 | −1 disables the transition. Indices 0 through 4,095 require an active source clip. |
| `transitionStart` | 0 | Scene seconds from 0 through 86,400 |
| `transitionDuration` | 0.25 | Seconds from 0 through 86,400. Zero cuts directly to the target at the start. |
| `nextOffset` | 0 | Target clip seconds from −86,400 through 86,400 |

At scene time `t`, the source samples `offset + t × speed`. The target samples `nextOffset + (t − transitionStart) × speed`. With `loop` enabled each clock wraps by its own clip length. Otherwise each holds at its endpoints. Negative speed reverses both local clocks. At speed zero both poses hold while the transition still advances. Choose the same clip twice to blend between two offsets.

For positive duration, let `u` be elapsed transition time divided by duration, clamped to [0, 1]. The target weight is `u²(3 − 2u)`. Meridian blends local translation, rotation, scale, morph weights and linear RGBA before skinning. The entity's [transform keys](animation.md) remain independent.

## Automation

`meridian-cli schema` exposes `clipTransition` and `entityDefaults.animation`. Inspect and [patch](automation.md) expand the defaults, including on older scenes. To clear the transition, remove all four fields in the same patch or reset them together to the defaults above. Compact saves then keep the original single-clip format.

Scene validation checks field types, bounds and combinations. Rendering and packaging also check that both selected clips exist in the linked model, even when only one currently contributes.

## Check a moving aperture

The [calibration tool](../tools/check-transition.py) builds an eight-blade mechanical iris, two animation clips and a 2.4-second scene. The clips share control of the blades from 0.70 to 1.70 seconds. At the midpoint, 1.20 seconds, the expected radius is 48.74 mm. This tests the model animation. The camera aperture stays fixed.

From the source root, use Python 3.10 or newer and the Windows CLI. Choose new directories for the scene and captures. To check software rendering, add `--warp` to the commands that invoke the renderer and choose separate outputs.

```powershell
python -B tools/check-transition.py iris
python -B tools/iris-check.py iris/iris.meridian iris-stills --cli bin/meridian-cli.exe
```

The [measurement script](../tools/iris-check.py) projects pixels back onto the blade plane, measures the area of the bright opening and compares its boundary with eight calculated edges. It checks 11 frames around the blend and four single-clip controls. Rerun the second command without `--cli bin/meridian-cli.exe` to inspect the same images again.

For a timing and compression check, put FFmpeg and FFprobe on the search path and run the following commands. The checker decodes all 72 frames and compares their timestamps, radii and edge positions with the geometric reference. It also compares the 11 shared frames with the stills. Keep the shutter closed so each exposure samples a single pose.

```powershell
bin/meridian-cli.exe movie iris/iris.meridian --out iris.mp4 --width 640 --height 640 --fps 30 --samples 1 --shutter 0
python -B tools/iris-check.py iris/iris.meridian iris-stills --movie iris.mp4
```
