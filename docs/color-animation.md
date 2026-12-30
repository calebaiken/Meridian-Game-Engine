# Animated GLB base color

Choose an imported model in **Scene**. Under **Model animation**, select a clip and look for **Base color animation** below **Loop clip**. Drag the playhead in **Cinematic** or press **F5** to preview. The clip's speed, offset and looping control its movement and colors together.

A material from the library replaces the GLB surface on that instance. To restore the imported color animation, choose **Material library → Original surface**. The object's own color still tints the result. Start with white for a neutral tint. **Rest pose** restores the imported material factors and geometry. Editing the material curves themselves still requires a tool that writes the GLB.

## Check a file before import

```powershell
.\bin-0.10.0\meridian-cli.exe inspect-model .\fixtures\AnimatedColorsCube.glb --clip 0 --time 0.25
```

The [Khronos reference export](blender.md#three-export-checks) has three retained channels, including one color channel. At 0.25 seconds, mesh 0 has approximately `[0.41, 0.41, 0.02, 1]` in linear RGBA. The last color key at 2.5 seconds holds through the three-second clip.

- `clips[i].channels` counts all retained tracks. `colorChannels` counts the supported base color tracks within that total. A track can target a material outside the selected scene, so this count can exceed the number of visibly animated materials.
- `pose.baseColors` lists only the affected imported mesh parts, in mesh order. Each entry has a zero-based `mesh` and a four-component `baseColorFactor`. The same material can appear on several mesh parts. An empty list means the sampled clip changes no factor on the loaded parts.
- `skippedChannels` counts omitted optional tracks. A partially supported file can have animated colors and still report `KHR_animation_pointer` in `unsupportedExtensions`. A skipped track cannot lengthen a retained clip.

## Supported targets

Meridian 0.10 supports the optional [KHR_animation_pointer](https://github.com/KhronosGroup/glTF/blob/748284ce8a88a147e7369ac404963d561a80b44f/extensions/2.0/Khronos/KHR_animation_pointer/README.md) target `/materials/{index}/pbrMetallicRoughness/baseColorFactor`. The index is a canonical, zero-based decimal integer. A material can use the defaults from the [glTF object model](https://github.com/KhronosGroup/glTF/blob/748284ce8a88a147e7369ac404963d561a80b44f/specification/2.0/ObjectModel.adoc#L174-L220), even when the PBR object is absent.

The file must declare the extension in `extensionsUsed`. Each target uses path `pointer`, omits `node` and addresses the whole vector once per clip. The importer rejects component paths, conflicting targets and invalid material indices. Other optional properties such as `metallicFactor` are skipped. A **required** animation pointer still fails import because Meridian implements only this subset.

| Input | Behavior |
| --- | --- |
| Time | Strictly increasing nonnegative float seconds. Up to 8,000,000 keys per input accessor. |
| Value | VEC4 float, signed or unsigned byte, or signed or unsigned short. Supports sparse overrides. Normalized integers use glTF conversion. Raw integers retain their numeric values. |
| Range | Every key component must be in [0, 1]. Derivatives can be signed and larger in magnitude. |
| STEP and LINEAR | One RGBA vector per key. Linear interpolation uses linear light. |
| CUBICSPLINE | At least two keys, each with incoming tangent, value and outgoing tangent. Derivatives scale by interval duration. The final color is clamped to [0, 1]. |
| Limits | At most 4,096 retained color tracks per clip. Each pointer extension object is limited to 64 KiB and nesting depth 64. The [rig budget](rigging.md#import-compatibility) still applies. |

The color factor replaces the original factor, even when a rest value is zero. The shader still multiplies by the texture, vertex color and instance tint. Imported OPAQUE, MASK and BLEND modes retain their normal behavior. MASK and BLEND use the sampled opacity for color, picking and shadows.

## What changes at runtime

The rig maps each source material index to its imported parts. Two materials with identical values remain independent. Public `samplePose` still provides geometry and bounds. In C++, `Pose::baseColors` is empty without color tracks. Otherwise its entries follow mesh order, with negative alpha marking unaffected parts.

The renderer can cull a pure color clip from its rest bounds before sampling, including a check for contributing shadows. Visible instances at the same clip time share a sample. A fully replaced material needs no color-only sample. The shader receives the new RGB through the existing linear tint and uses the model's unused sprite cell word for alpha. The instance format stays at 96 bytes. Switching from a deforming clip to a pure color clip releases its separate vertex stream.

The [vendored cgltf changes](../vendor/cgltf.h) preserve pointer targets, compare ASCII keys with JSON escapes and check animation sampler indices without rounding. glTF [allows integral decimal and exponent notation](https://github.com/KhronosGroup/glTF/blob/748284ce8a88a147e7369ac404963d561a80b44f/specification/2.0/Specification.adoc#L426-L433). Repeated animation target, path, sampler and interpolation fields are rejected. [Meridian's resolver](../engine/color_target.cpp) handles property recognition and layout checks. [Native sampling](../engine/rig.cpp) handles key decoding, interpolation and material assignment.

## Reproduce

```powershell
ctest --test-dir build -C Release -R 'color|rig|inspect-model' --output-on-failure
.\build\out\Release\test-qa-color-render.exe --warp
.\build\out\Release\test-qa-color-render.exe --hardware
cmake --build build --config Release --target bench-color
.\build\out\Release\bench-color.exe
```

The optional [benchmark](../tests/bench-color.cpp) checks equivalent sampled values and bounds before timing. It alternates full and render-only CPU sampling with identical sequences of 16 phases, including a checksum. Separate untimed WARP draws compare a pure color clip against the same color with an identity translation. They measure upload payloads and compare pixels. Neither measurement determines interactive frame rate.

The [Blender export checks](blender.md#three-export-checks) include commands for an independent PNG and H.264 decode. They use local copies of the credited assets.
