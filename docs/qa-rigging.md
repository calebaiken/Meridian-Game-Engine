# Independent GLB animation review

**Release retest passed all 129 assertions on December 29, 2026.** Vega reran the independent CPU and Direct3D 11 WARP suite against Lyra's animation changes and Astra's renderer changes. All seven initial failures passed. The executable exited with code 0. The initial run stopped each failing case at its first assertion, giving 113 passing assertions and seven failed cases.

## Retest evidence

- Tick 3,480 at 120 Hz produced exactly 29 seconds and phase zero. The clock computes elapsed time from ticks at each rate and carries rounding error across rate changes. The sampler wraps a loop phase that rounds to the terminal float key. Both one-second and 0.1-second STEP tests retained the final key when looping was disabled.
- The signed byte stream and sparse signed short stream both reached model X = −1. Both decode paths clamp only normalized signed integers. The clip name containing quotes and a backslash round-tripped through both metadata APIs.
- The animated and static transparency probes returned green = 68 at the same pixel. Depth sorting uses the transformed center of the posed bounds. This case covers two separate translucent entities. It does not establish correct sorting of intersecting triangles within a mesh.
- A missing animated model outside the camera now generates a warning before culling. The suite also confirmed that phase reuse, sparse interpolation and the two geometric references still pass.

The tested `test-qa-rigging.exe` SHA-256 was `188D15256C8B64F7E47F5C84B3EB3DD69F950A8A9549B1B8D7047BD74B3B9D5B`. The executable was built at 01:08:17 local time. The captured console output is in the workspace at `team/results/qa_rigging.txt`.

## Import review after the test build

Edits to `engine/assets.cpp` and `tests/rig.cpp` continued after this executable was built. The later importer filters optional channels with an extension and no core target node. The new mixed-channel fixture exercises this rule for [KHR_animation_pointer](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_animation_pointer/README.md#extension-usage). That review was by source inspection. Rebuild the engine and the rig, material and QA tests before applying the verdict to those changes.

Additional cases proposed for importer coverage

1. Put an optional pointer-only clip before a regular translation clip. Check that file metadata and the loaded model agree on names, indices and durations, and that sampling the second clip still moves the expected vertex.
2. Give an optional pointer the last key at five seconds, surrounding a two-second core translation with ignored channels. Check both metadata paths and the loop boundary of the retained animation. Repeat with the extension required and verify the diagnostic identifies it.
3. Apply optional meshopt data to a skin's animation output while leaving the core values intact. Compare its sampled vertices against the uncompressed fixture. Repeat with a required compressed stream to check rejection.

## Initial findings

| Check | Observed result | Expected result |
| --- | --- | --- |
| Fixed tick wrap | At tick 3,480 at 120 Hz, the clock read 28.999999999998995 seconds. The one-second STEP clip displayed X = +0.5. | At 29 seconds the clip starts again at X = −0.5. |
| Short loop | Sampling a 0.1-second STEP clip at double precision 0.1 displayed its last key. | The looping interval excludes that key. A non-looping clip can display it. |
| Signed byte keys | The minimum signed byte produced normalized model X = −1.003937. | X = −1. |
| Sparse signed short keys | The minimum signed short produced X = −1.000015. | X = −1. |
| Clip labels | The imported name retained JSON escapes for quotes and backslashes. | Both metadata APIs should return the authored string. |
| Transparency | Moving a half-transparent red triangle across a green one via its GLB track produced a green channel of 20 at the probe. | The equivalent static placement gave 68. The animated draw should agree to within two channel levels. |
| Missing link | An animated GLB that could not load gave no warning when its rest box was off camera. | Warn before culling because a missing file leaves the animated bounds unknown. Export relies on this warning. |

The [Khronos animation sampler rules](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#animations) require saturation at −1 when decoding normalized signed integer components. The loop convention follows the [Meridian playback contract](rigging.md).

## Passing evidence

- Scalar trigonometric predictions matched reflected, nonuniformly scaled parent transforms, shortest-arc rotation, winding, tangent sign, inverse-transpose normals and posed bounds across five seeks.
- Two counter-rotating joints, translated inverse binds, normalized unsigned 16-bit weights and a sparse morph agreed with direct weighted point calculations.
- A known cubic polynomial matched both unequal key intervals and held endpoints. This fixture combines an interleaved base stream with tightly packed sparse overrides and nonzero byte offsets.
- Direct3D 11 WARP picked the correct IDs when a culled pose became visible, reused identical phases, kept independent phases separate and released the extra stream when phases merged.

## Reproduce

With the Release test targets built from the intended source revision, run the independent suite and related checks from the project root.

```powershell
.\build\out\Release\test-qa-rigging.exe
ctest --test-dir build -C Release -R '^(qa-rigging|rig|rig-render|materials|runtime)$' --output-on-failure
```

The [independent test](../tests/qa-rigging.cpp) reuses the fixture writer and assertion helpers. The reference poses use scalar arithmetic and the transparency reference uses a separate static draw. Fixtures are temporary numerical triangles. The initial library SHA-256 was `2A73332A31BB9EA3CB6702BEA7E0AA42EF316DC983B498B0E2C951E42B2C2176`.

This pass used software rasterization. Physical GPU playback, interactive clip selection, third-party exported models and a completed movie export remain unverified by this suite. The editor's warning-to-export path was inspected in source.
