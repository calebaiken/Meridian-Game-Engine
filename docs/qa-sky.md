# Independent D3D11 sky checks

**Pass on December 29, 2026.** The [readback suite](../tests/qa-sky.cpp) passed all 165 assertions on D3D11 hardware and all 165 on WARP. Both runs exited with code 0. Both reported a maximum error of two RGB codes, a 559,136-byte sky and a background RGB of (179, 131, 71).

| Roughness | Reference red | Hardware | WARP |
| --- | --- | --- | --- |
| 0.5078125 | 173 | 172 | 173 |
| 0.7421875 | 149 | 148 | 148 |
| 0.9921875 | 99 | 98 | 98 |

The tested executable's SHA-256 was `50F3E069FCA055C8AD4E4812CA7B4A4978330D9067290D34E314F2489442EB4E`. The [console log](evidence/graphics/20261229-070421/console.txt) includes both drivers. The board chart uses a separate Gauss–Legendre integration with 48 and 96 points per axis. The largest difference in linear response across 241 roughness samples was `1.79e−14`. Both integrations reproduced the rounded reference column.

The [optimized build](evidence/graphics/20261229-071448/inputs.csv) had a `test-qa-sky.exe` SHA-256 of `EF9AD1C7CD26BB1F7D6A1AF82C87FD4030EC70295C1AA96C8FEFA52540AD387A`. At 07:14 UTC both drivers passed all 165 assertions again. The [hardware and WARP console logs](evidence/graphics/20261229-071448/console.txt) each matched their earlier counterparts byte for byte.

Run both commands from the workspace root after building Release.

```powershell
.\build\out\Release\test-qa-sky.exe
.\build\out\Release\test-qa-sky.exe --warp
```

The first command attempts hardware and falls back to software. The output names the driver used. A hardware result requires the explicit `hardware` line.

## Rendered probes

The central pixel of a 129 × 129 image lies on the viewing axis. A white plane faces the camera under a 32 × 16 sky with no direct light. RGBE bytes (160, 80, 32, 127) give linear RGB (160.5, 80.5, 32.5) divided by 512. A separate fixture puts red on +Z, green on +X and blue on +Y with dimmer opposing hemispheres. The checks cover a wrapped longitude seam, both latitudes, yaw of +90°, −90° and 180°, and both surface and background orientation.

At normal incidence the clamped DFG lookup samples column 63 of 64. An independent integration over incoming light directions uses 512 × 1,024 and 1,024 × 2,048 midpoint samples with Richardson extrapolation. The [CPU comparison](qa-prefilter.md) describes the correlated Smith and Schlick model.

| Roughness at sample center | DFG A | DFG B |
| --- | --- | --- |
| 32.5 / 64 | 0.9094968655 | 0.0000389074 |
| 47.5 / 64 | 0.6379305066 | 0.0000611493 |
| 63.5 / 64 | 0.3162068709 | 0.0000413464 |

A white metal returns the sky times `A + B`. A white dielectric returns the sky times `0.96 + 0.04A + B`. Ambient, occlusion and sky gain multiply the indirect term. The visible background uses sky gain independently of ambient, and hiding it leaves surface illumination unchanged. The display reference applies exposure, the engine's ACES fit and the sRGB transfer. Up to three output codes per channel allow for packed sky inputs, filtering and intermediate storage.

Unlit content preserves authored sRGB at unit exposure on an isolated plane. This matches the established imported GLB checks in [materials.cpp](../tests/materials.cpp). The tolerance is two display codes per channel in all six styles for Space and Flat. Test colors use thirds in the retro styles so they lie on both palettes. Lit surfaces and the visible HDR backdrop use the filmic transfer in Realistic and Cinematic in Space and Layered. The inactive-mode checks use a deliberately missing sky path to catch unnecessary imports.

Exposure remains a deliberate global adjustment. Cinematic screen-space occlusion can darken an unlit object near another surface. That limitation remains open. The isolated plane avoids this interaction.

## Resources and recovery

The uniform fixture should occupy 559,136 logical bytes. This covers 160 bytes of constants, a 32,768-byte DFG table, six reflection levels totaling 524,160 bytes and 2,048 panorama bytes. Driver allocation overhead is excluded. Targeted invalidation, full clearing, missing-file caching, repaired imports and object picking are checked separately.

A 1 × 3,072 source exercises the 2,048-row upload limit. Its northernmost texel fills about 4/9 of the first output cell by solid angle. The exact fraction is `[sin(π/6144) / sin(π/4096)]²`. The test copies the bound panorama to staging memory and checks this polar average, subnormal round-to-even ties and finite saturation in R11G11B10. Clearing the cache must unbind texture slots 12 through 14.

These fixtures check selected directions, material responses and cache transitions. They do not establish fidelity for arbitrary panoramas, the separate width limit, all graphics adapters or the live editor. The [diffuse projection](qa-radiance.md) retains a measurable far-side response for isolated bright sources.
