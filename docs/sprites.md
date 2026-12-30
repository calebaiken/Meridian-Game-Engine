# Sprite-sheet animation

One sprite clip can drive many entities. Each sprite chooses its own image, speed, offset, looping and mirror axes. A clip describes the grid and frame order, so sprites with matching layouts can share one timeline. The sampler works in texture space and has no camera or renderer dependency.

## Define a clip

Count cells from zero, starting at the top left and moving across each row. A sheet with four columns and three rows has cells 0 through 3 on its first row and 8 through 11 on its last. An empty `frames` list walks the entire sheet once in that order, one tick per cell.

For variable holds, list the cells and their integer durations. This scene fragment defines a one-second clip with eight ticks. The repeated cell at index 5 has a different hold on each visit.

```json
{
  "spriteClips": [
    {
      "id": 47, "name": "Variable timing", "columns": 4, "rows": 3, "fps": 8,
      "frames": [
        {"cell": 5, "ticks": 2},
        {"cell": 9, "ticks": 1},
        {"cell": 5, "ticks": 3},
        {"cell": 7, "ticks": 2}
      ]
    }
  ]
}
```

On a sprite entity, set `spriteClip` to `47`. Keep `animation.clip` at its default `-1` on sprites. A nonnegative value selects a GLB clip and is only valid on a model. A `spriteClip` of `0` shows the entire image. Both `flipX` and `flipY` default to `false` and also work on full images.

The image width must divide evenly by the column count and the height by the row count. Use the same layout on each linked material map. The renderer clamps grid samples to the outer texel centers of the selected cell and reads the original texture level. This keeps neighboring cells out of the filter footprint. Very small sprites may show aliasing because the lower-resolution levels of a whole sheet mix its cells.

| Local time in seconds | Frame index | Sheet cell |
| --- | ---: | ---: |
| `[0, 0.25)` | 0 | 5 |
| `[0.25, 0.375)` | 1 | 9 |
| `[0.375, 0.75)` | 2 | 5 |
| `[0.75, 1)` | 3 | 7 |

## Layer order in 2D

The 2D renderer draws the hierarchy from first row to last. Later rows cover earlier ones regardless of their depth. Transparent holes leave the color and pick ID underneath intact. A box, sphere or cylinder contributes its silhouette once. An imported model uses depth between its own parts and keeps its position in the layer stack. Select one or more rows in the scene workspace. **Back one** and **Forward one** move the selection past one neighboring row. **Send to back** and **Bring to front** move it to the nearest boundary. Locked rows stay fixed and prevent crossings. Both operations preserve order within a group and form a single undo step. The buttons are unavailable during simulation and cinematic playback.

The saved entity array is the layer order. Keep IDs stable when reordering it through code. In 2.5D and 3D, depth determines visibility and transparent surfaces are ordered back to front. Switching dimensions retains the saved rows and transforms.

## Timing

The local clock in seconds is `animation.offset + animation.speed * sceneTime`. The clip's `fps` is its tick rate. A frame with `ticks` ticks lasts `ticks / fps` local seconds. Each interval includes its start and excludes its end. No playback history is needed to seek, skip ahead or rewind.

Sprite cells change discretely. The entity can still move between [transform keys](animation.md) using cubic smoothstep easing or a cut. Both tracks read the same scene time. Changing sprite speed leaves the movement track alone.

- With looping enabled, whole cycles wrap in both directions. At exactly one second the example returns to cell 5. At -0.125 seconds it shows cell 7.
- With looping disabled, early times hold the first frame and times at or beyond the duration hold the last.
- Speed zero holds the offset. A negative speed moves backwards from the same offset. To play the example backwards once, set `speed` to `-1`, `offset` to `1` and `loop` to `false`.

For export frame `i`, pass `double(i) / outputFps` in seconds. Keep the playhead in double precision from its source. The stored speed and offset use the same single-precision fields as other entity animation. A rounded input cannot recover an earlier, more precise timestamp.

For nonzero speed the sampler checks the scene-clock boundary of tick `k` by evaluating `(k - offset * fps) / (speed * fps)` in double precision. An exact boundary selects tick `k`. Positive speed reaches it from below and negative speed reaches it from above. This handles cases such as `(29.0 / 100) * 100` rounding down, and reverse playback at `17.0 / 24` with offset one. A uniform tolerance would also promote the immediately preceding representable time. A paused clip uses the stored offset directly.

Looping reduces the integer tick modulo the total tick count. At magnitudes of at least `2^52` scaled ticks, some adjacent tick boundaries can coincide in a double clock. The sampler then splits the scaled product using a fused multiply-add, reduces whole seconds before multiplying by the integer tick rate and retains the fractional contribution and offset. This bounds the integer conversion even for extreme finite clocks. It cannot restore time resolution already lost by the caller.

## C++ API

```cpp
#include "engine/scene.hpp"
#include "engine/sprites.hpp"

using namespace meridian;

SpriteLibrary library; // Keep this between frames.

// At a scene edit or once before a group of draws
library.sync(scene.spriteClips);

// For an entity at the current playhead
SpriteSample s = library.sample(entity, scene.sampleTime);
```

`s.frame` is the index in the playback order and `s.cell` identifies the selected grid cell. The normalized UV endpoints `(s.u0, s.v0)` and `(s.u1, s.v1)` already include both mirrors. Apply the endpoints once. The sampler reports exact cell edges in normalized texture space. Texture filtering, alpha and any edge inset belong to the renderer.

`library.find(id)` returns a pointer to the compiled timeline or `nullptr` for zero or an unknown ID. The pointer stays valid until a successful rebuild, `clear()` or library destruction. A timeline exposes `duration()` in seconds, `totalTicks()`, `frameCount()` and `sample(seconds, animation, flipX, flipY)`. An editor can also construct a standalone `SpriteTimeline(clip)`. The timeline owns a snapshot, so changes to source data take effect on the next successful sync.

Unchanged syncs compare the bounded clip contents without allocating. Edits to transforms, cameras and other scene data are outside this comparison. Rebuilds retain one sorted ID index, clip metadata and one eight-byte step per explicit frame on Windows x64. Each step holds an exclusive cumulative tick and a cell number. A full implicit grid needs no per-cell storage. Sampling uses a binary search for a clip ID and a second binary search for an explicit frame. Implicit frame selection uses arithmetic. Read-only sampling can run concurrently when no thread is modifying the library.

## Limits and failures

| Field | Accepted values |
| --- | --- |
| Clip ID | Unique integer from 1 through 2,147,483,647 within the clip list |
| Clip name | 1 through 128 valid UTF-8 bytes, excluding C0, DEL and C1 controls |
| Columns and rows | 1 through 256 on each axis |
| Tick rate | 1 through 1,000 per second |
| Explicit cell | 0 through `columns * rows - 1` |
| Ticks per explicit frame | 1 through 1,000,000 |
| Frames per clip | Up to 4,096 explicit frames or up to 65,536 implicit cells |
| Scene capacity | 4,096 clips and 65,536 explicit frames across the scene |
| Playback | Finite seconds, speed from -100 to 100 and offset from -86,400 to 86,400 seconds |

The largest explicit clip contains 4,096,000,000 ticks. Its exclusive cumulative ends fit unsigned 32-bit storage. The public count is 64-bit. `validateSprites(scene)` checks all clips and references, including disabled entities. Only sprites may use a nonzero clip or mirror flags. Invalid data, missing referenced clips and invalid playback parameters throw `std::runtime_error`. A failed sync leaves the previous library intact.

`tests/sprites.cpp` checks tick boundaries and their two nearest floating-point neighbors, integer export schedules, signed clocks, UTF-8, UV orientation, edit detection, capacity limits and ordinary allocation counts. Its CPU checks cover timeline selection. Visual sampling and export require separate renderer and media checks.

Run `build\out\Release\test-sprites.exe` after building the Release test target. The stress fixture contains 16 clips with 4,096 explicit frames each and 4,080 implicit 256 × 256 grids. Its first sync requested 918,206 bytes through ordinary C++ allocation calls on the tested Windows x64 build. Eight unchanged syncs and 262,144 sample queries made zero further ordinary allocations. This measurement excludes the source scene, allocator overhead, texture data and renderer resources.
