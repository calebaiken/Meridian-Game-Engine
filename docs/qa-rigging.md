# Independent GLB animation review

**Independent development candidate signoff on December 29, 2026.** Vega leads animation QA. Lyra owns implementation signoff. The [integrated retest](evidence/graphics/20261229-075259/console.txt) started at 07:52:59 UTC. All 22 runs from 15 binaries passed, including separate D3D11 hardware and WARP runs for seven suites.

The [input manifest](evidence/graphics/20261229-075259/inputs.csv) identifies the accepted binaries. SHA-256 values for all 74 entries matched before and after testing. Each executable was newer than its test source and the measured library. The library included the corrected Pixel32 shader. This review covers these development binaries. Interactive editor use and long exports remain outside this verdict.

## Integrated checks

| Area | Evidence | Result |
| --- | --- | --- |
| Import | Optional channels, unsupported requirements, clip indices, signed key formats, embedded materials and replacing a loaded model | 302 rig checks and 163 independent checks passed across the animation suite |
| Playback | Reverse and paused clips, independent phases, looping, endpoint holding and culling | The animated and static transparency probes both returned green 123 after the renderer changed to linear compositing |
| Skinning | Posed vertices, normals, tangents, inverse binds, morphs, silhouettes, shadows and picks | 19 GPU animation checks passed on each of hardware and WARP |
| Timing | Tick 3,480, subsecond STEP boundaries, clock changes, fixed-step runtime and movie time stamps | 135 runtime checks passed. At 120 Hz, tick 3,480 was exactly 29 s with phase 0 |
| Environment | [RGBE and diffuse](qa-radiance.md), [GGX and DFG](qa-prefilter.md), [sky and materials](qa-sky.md) | 581 and 461 RGBE checks, 151 and 499 GGX checks, plus 165 sky, 26 material and 43 lighting checks on each driver |
| Lighting and shadows | [Tiled lights](qa-lights.md), [linear bloom](qa-bloom.md) and [retro palettes and sun shadows](qa-shading.md) | Each driver passed 61 light, 123 bloom and 439 shading assertions. The hidden animated caster changed the red channel from 15 to 128, back to 15 and then 128 over an HDR sky. |

| Integrated artifact | SHA-256 |
| --- | --- |
| Portable `inputs.csv` | `2A4952AB0A17186A3318543037857D6C11D24B84FBE93436ED682AAF6B1F4CB5` |
| Portable `console.txt` | `8E233D727DAA755D3CF28B819F1246B4FB10D1F430941076C8C16FC385DCED47` |
| `meridian.lib` | `9FC36FBB0345DE8DFF3B5C957CFB1C31D4029906F0BC8864B412C09CA91A07DC` |
| `test-qa-rigging.exe` | `452FABD45150A1555B09A64FFCA8760A930205044C84EA387EC4C9009E5B96D4` |

### Movie verification

The [cinematic test](../tests/cinematic.cpp) rendered two 18-frame WARP sequences at 320 × 180, 24 fps. It wrote H.264 with an AAC silence track, decoded the video and checked frame timestamps and luma against preview samples. Peak mean luma error was 0.6475 for camera and transform motion and 0.145 for the two-joint GLB. At double playback speed the one-second clip looped at frame 12. All 11,007 sampled silhouette classifications matched the analytical positions in both preview and decoded video. The test excludes a 1.5-pixel band near triangle edges.

## Earlier builds

The base candidate passed 16 runs from 12 executables at 07:04 UTC. It had 156 independent rigging checks, 150 builder GGX checks and 14 lighting checks per driver. The 07:14 follow-up added the revised model cache and checked the optimized sky filter. Tiled lighting and bloom passed at 07:25. The retro palette and sun shadow checks passed at 07:46 after a correction to Pixel32 display rounding.

The [captured output](evidence/graphics/20261229-070421/console.txt) and [input manifest](evidence/graphics/20261229-070421/inputs.csv) identify the 07:04 run. SHA-256 values for 61 recorded inputs were unchanged between the preflight and post-run checks. Every test source predates its measured executable. The CPU-only runtime, RGBE and GGX executables were reused from earlier builds. Their input implementations predate the corresponding binaries. The graphics tests and both rig executables were built after the measured library.

| Measured artifact | SHA-256 |
| --- | --- |
| Portable `inputs.csv` | `E4C8149F5BD69B24B23175FE7ED7BE213AD2DB9D7D00D2BDBB7D5874B249C446` |
| Portable `console.txt` | `50BADA6ACE31FDBA196992EF4B191F7D0DB9A6A2DFCE00B6E89EB66286305BB2` |
| `meridian.lib` | `62FE9BEA8FD308A81CA0515EE667A30F3F125127D4B447D8F33158309834DC6F` |
| `test-qa-rigging.exe` | `BFA4D9F57EB6532E540F9BB2D78AB1AAACAE0420C9E77DCB9CE4C6DE73F5B085` |
| `test-rig.exe` | `9863184C7686F4D8EA7BD9C1EAFFCB643DDD002738758CBDC03ABB9CDD5F10E7` |
| `test-rig-render.exe` | `9DC797607CA3CC86BC76EC776175C06756C8B5A6EC14AE0A562482AFCBC89864` |
| `test-cinematic.exe` | `A280EEE9F340713AC7011A718C22287C51AE3FD392B68791224D3CB89093292D` |
| `test-qa-sky.exe` | `50F3E069FCA055C8AD4E4812CA7B4A4978330D9067290D34E314F2489442EB4E` |

## First regression retest

The first Release retest passed all 129 assertions on December 29, 2026. Vega reran the independent CPU and Direct3D 11 WARP suite against Lyra's animation changes and Astra's renderer changes. All seven initial failures passed. The executable exited with code 0. The initial run stopped each failing case at its first assertion, giving 113 passing assertions and seven failed cases.

- Tick 3,480 at 120 Hz produced exactly 29 seconds and phase zero. The clock computes elapsed time from ticks at each rate and carries rounding error across rate changes. The sampler wraps a loop phase that rounds to the terminal float key. Both one-second and 0.1-second STEP tests retained the final key when looping was disabled.
- The signed byte stream and sparse signed short stream both reached model X = −1. Both decode paths clamp only normalized signed integers. The clip name containing quotes and a backslash round-tripped through both metadata APIs.
- The animated and static transparency probes returned green = 68 at the same pixel. Depth sorting uses the transformed center of the posed bounds. This case covers two separate translucent entities. It does not establish correct sorting of intersecting triangles within a mesh.
- A missing animated model outside the camera now generates a warning before culling. The suite also confirmed that phase reuse, sparse interpolation and the two geometric references still pass.

The tested `test-qa-rigging.exe` SHA-256 was `188D15256C8B64F7E47F5C84B3EB3DD69F950A8A9549B1B8D7047BD74B3B9D5B`. The executable was built at 01:08:17 local time.

## Additional import cases

The importer changed after the first retest. The expanded suite exercises optional [KHR_animation_pointer](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_animation_pointer/README.md#extension-usage) channels without core target nodes and a meshopt alternative attached to a joint translation output.

1. A material-only clip precedes a mixed clip. File metadata and the loaded model must agree on names, indices and durations. The first clip samples the rest pose.
2. Four- and five-second optional tracks surround a two-second core translation. The retained translation must wrap at two seconds. The test checks vertex position before, at and after this boundary.
3. An intentionally opaque meshopt alternative leaves the core animation values intact. The predicted normalized Y coordinates for three vertices are −0.5, `t − 0.5` and `0.5 + 191t/255`. This checks fallback and the secondary weight group. It does not test a meshopt decoder.
4. Marking either extension required must reject both model import and clip discovery. The builder's `rig` test checks the names in the diagnostic.

### Model cache regression

The [focused retest](evidence/graphics/20261229-071448/console.txt) passed all 163 independent rigging assertions, including the seven new cache checks. The [tested binary manifest](evidence/graphics/20261229-071448/inputs.csv) identifies `test-qa-rigging.exe` with SHA-256 `7EA05087B246CD1F8B7BFA14C468477A965C8228744E2F85B2AE544948E70CE3`.

The renderer can accept an already decoded GLB through `primeModel`. The added WARP fixture first requests a nonexistent path. It then seeds that path with an in-memory, two-joint skin and discards the source model before drawing. The projected triangle at X = 0.25 occupies Y from −1 to −0.25 at rest. The child joint raises its lower boundary to +0.25. Two pixel probes distinguish these poses. An empty replacement must preserve the existing frame and upload no new vertices. A second valid model at the same clip index and timestamp must replace the pose. Explicitly reloading the still-missing path must produce a fresh warning.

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
ctest --test-dir build -C Release -R '^(qa-rigging|rig|rig-render|cinematic|materials|runtime|lighting|radiance|qa-radiance|prefilter|qa-prefilter|qa-sky|qa-lights|qa-bloom|qa-shading)$' --output-on-failure
foreach ($suite in 'rig-render', 'materials', 'lighting', 'qa-sky', 'qa-lights', 'qa-bloom', 'qa-shading') {
    & ".\build\out\Release\test-$suite.exe" --warp
}
```

The [independent test](../tests/qa-rigging.cpp) reuses the fixture writer, a base skin and assertion helpers. The reference poses use scalar arithmetic and the transparency reference uses a separate static draw. Fixtures are temporary numerical triangles. The initial library SHA-256 was `2A73332A31BB9EA3CB6702BEA7E0AA42EF316DC983B498B0E2C951E42B2C2176`.

## Residual risks

The independent `qa-rigging` executable always uses software rasterization. `rig-render` separately reports which D3D11 driver it used. Interactive clip selection, third-party exported characters and long-form movie timing remain outside this suite. The editor's warning-to-export path was inspected in source. Animated scale passing through zero can reverse face winding while the original index buffer stays fixed. The [playback documentation](rigging.md) describes this limitation. The isolated [D3D11 sky probes](qa-sky.md) do not test contact darkening of unlit objects by cinematic screen-space occlusion.
