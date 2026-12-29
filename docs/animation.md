# Transform animation

An entity's optional `keys` array animates its position, Euler rotation and size together. The scene's top-level `keys` array controls the camera. Both use seconds on the same timeline.

| Transform key field | Meaning | Default |
| --- | --- | --- |
| `time` | Seconds from sequence start | 0 |
| `position` | Center in metres, XYZ | [0, 0, 0] |
| `rotation` | Unwrapped Euler angles in degrees, XYZ | [0, 0, 0] |
| `size` | Full extent in metres, XYZ | [1, 1, 1] |
| `cut` | Hold the previous key until this key's time | false |

For example, this entity property rotates through two complete turns while moving two metres. Include all three vectors when authoring JSON. An omitted vector uses the table default independently of the entity's base transform.

```json
{
  "keys": [
    {"time": 0, "position": [0, 0, 0], "rotation": [0, 0, 0], "size": [1, 1, 1]},
    {"time": 4, "position": [2, 0, 0], "rotation": [0, 720, 0], "size": [2, 1, 1]}
  ]
}
```

Key times must increase strictly and lie in the inclusive interval from zero to `scene.duration`. Size components must be in [0.0001, 100000]. Each interval uses cubic smoothstep, with weight 3u² − 2u³ at normalized time u. Each component eases to a stop at the key. Authored Euler values interpolate directly. For example, 350° to 370° travels forward 20°, while 350° to 10° travels backward 340°.

An incoming cut switches exactly at the marked key. Before the first key and after the last, playback holds the nearest endpoint. A single key holds throughout the sequence. An entity with no keys retains its current transform.

## Native API

`setTransformKey(entity, time, cut)` copies the current transform into the track in time order. It replaces an existing key within 0.0001 seconds, matching camera key insertion. The setter enforces the overall time range from 0 to 3,600 seconds. Validate the complete scene to check its specific duration.

```cpp
#include "engine/scene.hpp"

void renderPose(const meridian::Scene& source, meridian::Scene& preview, float time) {
    preview.camera = meridian::sampleCamera(source, time);
    meridian::sampleTransforms(preview, time);
}
```

Initialize `preview` with a copy of `source` before sampling and refresh it when the authored scene changes. Sampling writes the three transform vectors to tracked entities, leaving their stored keys, velocities, materials and other properties intact. It is safe to seek backward and forward without replaying earlier frames.

Physics and transform animation both write positions. Keep an animation preview separate from a running physics simulation unless the host explicitly coordinates them. The animation API operates on whole entities and does not deform vertices or animate skeletal joints.

Run `ctest --test-dir build -C Release -R scene --output-on-failure` after building to verify interpolation, multi-turn rotations, cuts, validation and file round trips.
