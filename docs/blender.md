# What Blender teaches us about Meridian

An artist can change a shape, move its origin or pose a skeleton. Each operation needs a clear owner. That separation is the most useful result of reading Blender for this editor.

Iris traced [object pivots and mesh editing](blender-modeling.md). Lyra traced [action evaluation and deformation](blender-animation.md). Both reviews use [Blender 4.5.0](https://github.com/blender/blender/blob/8cb6b388974a817afedf1317ce26f0c75aa5f181/source/blender/blenkernel/BKE_blender_version.h#L19-L24). The Blender manual describes the [glTF handoff](https://docs.blender.org/manual/en/4.5/addons/import_export/scene_gltf2.html). These were remote source and documentation reviews. No Blender code was copied into Meridian.

[Reverse Engineer Anything](https://github.com/morluto/rea) previously helped inspect the [Windows resources in Meridian](engine-review.md). It was not run against Blender. The source lets us follow editor decisions into data structures, including names and comments that an optimized executable can discard. No Blender installation, add-on connection or comparative Blender performance test was available.

## Decisions in Meridian

- **Object transforms.** In a group, choose **Individual origins** to resize or rotate every unlocked part in place. A shared handle still gives the artist a single place to drag. See [pivot checks](qa-pivots.md).
- **Animation.** An imported clip can share one keyframe search among several tracks while each track evaluates its own interpolation. [Paired measurements](qa-rig-intervals.md) separate the cost of finding keys from the cost of deforming large meshes.
- **Interchange.** A usable mesh can arrive with incomplete motion or material features. The editor reports this on import. [`inspect-model`](rigging.md#inspect-a-glb-before-linking-it) exposes the same information to people and scripts, including per-clip counts and sampled bounds.

## Three export checks

The header of each unmodified fixture identifies Khronos glTF Blender I/O. The versions below are the exporter identifiers recorded in those files. We did not export them using Blender 4.5. Each link gives the original asset, license and credit at [the tested revision](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/6927e3f720516e33929f0361d564a2c075f4b3d2). None of these assets ships with the engine.

| Khronos fixture and credit | Exporter | Native inspection |
| --- | --- | --- |
| [Animated Colors Cube](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/6927e3f720516e33929f0361d564a2c075f4b3d2/Models/AnimatedColorsCube/README.md), Ed Mackey, 2024, CC0 | 4.2.57 | 4 meshes, 96 vertices, 48 triangles. Translation and rotation work. Version 0.8 skipped the optional `KHR_animation_pointer` color track. Version 0.10 [plays all three tracks](color-animation.md). |
| [Anisotropy Disc Test](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/6927e3f720516e33929f0361d564a2c075f4b3d2/Models/AnisotropyDiscTest/README.md), Eric Chadwick, 2023, CC0 | 3.6.27 | 12 meshes, 3,279 vertices, 2,788 triangles. Meridian reports the unsupported optional `KHR_materials_anisotropy` layer. |
| [Negative Scale Test](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/6927e3f720516e33929f0361d564a2c075f4b3d2/Models/NegativeScaleTest/README.md), Ed Mackey for Analytical Graphics, Inc., 2023, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | 3.3.32 | 11 meshes, 3,958 vertices, 7,724 triangles and two decoded images totaling 2,097,152 bytes. No unsupported declarations. |

At 0.25 s the animated cube has rotated 45° about Y. Relative to the original Z extent of 2, the combined half-depth must be √2 / 2. Meridian returned 0.707106769. The measured X and Y bounds stayed at ±0.5. At the same time the upper cube's base color is approximately [0.41, 0.41, 0.02, 1]. Eight native frames also checked the displayed colors against the known values in the file. These tests cover the GLB handoff. Pixel agreement with Blender itself remains unmeasured.

For a local repeat, place the three original `glTF-Binary/*.glb` files together in a folder. [The check](../tools/check-blender-exports.py) verifies SHA-256 before and after the read, invokes the native importer, compares the diagnostic fields and checks the pose to within 0.000001. It performs no downloads.

```powershell
python -B tools/check-blender-exports.py .\bin-0.10.0\meridian-cli.exe .\fixtures
```

For the optional image checks, use Pillow for PNGs and FFmpeg with FFprobe for [independent movie decoding](../tools/check-color-movie.py). The last command accepts `--save` with a new MP4 path to keep the verified calibration movie.

```powershell
python -B tools/check-blender-exports.py .\bin-0.10.0\meridian-cli.exe .\fixtures --render hardware
python -B tools/check-blender-exports.py .\bin-0.10.0\meridian-cli.exe .\fixtures --render warp
python -B tools/check-color-movie.py .\bin-0.10.0\meridian-cli.exe .\fixtures\AnimatedColorsCube.glb
```

Compare [the original results](evidence/0.8.0/checks.txt) with [0.10](evidence/0.10.0/checks.txt) under `interop-check`. A successful GLB import does not imply support for editing a Blender project, its procedural modifiers, bone constraints or node materials.
