# GLB animation in Meridian

## Play a linked model

1. Export one self-contained glTF 2.0 binary file with uncompressed triangle meshes, embedded textures and animation channels. Keep the GLB beside its scene.
2. In **Scene**, import the GLB and select its hierarchy entry. Under **Model animation**, choose a named clip. **Rest pose** leaves the imported model at its original joint transforms and morph weights.
3. Set **Speed**, **Offset (s)** and **Loop clip**. Press **F5** to advance on the fixed simulation clock. Switch to **Cinematic** to scrub, preview and export. A model can keep its own independent entity transform track during a clip.
4. After re-exporting the GLB, choose **File > Reload linked visuals**. Clip references use zero-based file order, so verify the selection if the exporter rearranged the clips.

A scale of `1` runs at the authored rate. A speed of `0` holds one pose. To play a 2.5-second clip backwards once, choose speed `-1`, set the offset to `2.5` seconds and disable looping. The offset is the local clip time at scene time zero.

The engine evaluates `offset + speed * sceneTime` in seconds. Looping wraps to the half-open interval `[0, duration)`, including for negative time. GLB keys use single precision. If a looping sample rounds to the final key at that precision, it wraps to zero. The preceding representable time still plays normally. With looping disabled the engine holds the closest endpoint outside that interval. Clip duration is the latest key across its retained channels. A channel with a later first key or an earlier last key holds its corresponding endpoint until a new sample is available.

The timeline's **K** and **Shift + K** controls author [whole-object and camera keys](animation.md). Use a DCC package to change the skeleton, weight painting or the GLB's embedded animation keys. Physics colliders follow the entity transform. Individual bones and morph targets have no automatically generated colliders.

## Inspect a GLB before linking it

`meridian-cli inspect-model path.glb [--clip INDEX [--time SECONDS]]` runs the editor's full importer on a local GLB. It reads the model without opening a scene or writing any files. For example, with the [CLI](automation.md) from a Release build and a model named `arm.glb` in the current directory, list the clips and inspect the first one at half a second.

```powershell
$cli = '.\build\out\Release\meridian-cli.exe'
$model = & $cli inspect-model .\arm.glb | ConvertFrom-Json
$model.clips
if ($model.clipCount -gt 0) {
    $frame = & $cli inspect-model .\arm.glb --clip 0 --time 0.5 | ConvertFrom-Json
    $frame.pose
}
```

The JSON report includes `meshCount`, `vertices`, `triangles`, `size`, `geometryBytes`, `textureCount`, `textureBytes`, `rigBytes`, `clipCount` and `clips`. Each clip has a zero-based `index`, `name`, `duration` in seconds, a count of retained `channels`, the subset `colorChannels` and a count of `skippedChannels`. A static model returns an empty clip list. Geometry bytes cover imported vertices and 32-bit indices. Texture counts and bytes count each shared decoded RGBA image once. Rig bytes measure retained animation data. These figures describe CPU data and exclude temporary buffers and GPU resources.

Choose an existing clip from 0 through 4095 to add `pose` to the report. Its `time` defaults to zero. The command accepts finite times from 0 through 86400 seconds and holds the final key when the request exceeds the clip's duration. It reports the clamped time, clip index and [`pose.baseColors`](color-animation.md#check-a-file-before-import). A missing clip, `--time` without `--clip`, duplicate options or an import failure returns exit code 1 with `ok` set to false and an `error` message on standard error.

**Read the two coordinate systems separately.** The model's `size` is its rest extent in imported units, with a minimum of 0.001 per axis. The sampled `pose.min` and `pose.max` are bounds in normalized model space, centered on the original rest bounds. Motion can carry them beyond ±0.5. Multiply each coordinate by the corresponding `size` component for its displacement from the rest center in imported units.

## Automation and C++

The optional scene field `animation` lives on each model entity. Its defaults are `{"clip":-1,"speed":1,"offset":0,"loop":true}`. Select a clip by its index from the GLB animation array. This [JSON Patch](automation.md) sets the first entity to play its first clip at half speed.

```json
[
  {
    "op": "add",
    "path": "/entities/0/animation",
    "value": {"clip": 0, "speed": 0.5, "offset": 0, "loop": true}
  }
]
```

A scene file validates the clip index against the supported range. Loading or rendering the linked model checks whether that particular clip exists. An unavailable clip generates a viewport warning and prevents publishing the affected export. The path-based `animationClips` overload reads clip names and durations without decoding texture maps. Both metadata APIs decode JSON escapes in clip names and return UTF-8 strings.

```cpp
#include "engine/rig.hpp"

using namespace meridian;

Model model = loadModel(entity.path);
auto clips = animationClips(model);
Pose pose;
PoseWorkspace scratch;

// Keep pose and scratch alive between frames on this worker.
if (samplePose(model, entity.animation, scene.sampleTime, pose, scratch)) {
    // pose.vertices[k] replaces model.meshes[k].vertices for this draw.
    // pose.min and pose.max are in the original normalized model space.
}
```

On Windows, initialize COM on the importing thread for embedded images. `Model::rig` owns immutable local geometry, node data, inverse binds and clip tracks. A rest-pose request returns `false` and leaves the output and workspace untouched. A missing or invalid clip raises an exception. Call `clipTime(model, animation, seconds)` to get a cache key for a specific rig and clip. `rigBytes(model)` counts logical data retained by the rig, excluding allocator overhead, temporary working sets and GPU resources.

### Reusing deformation storage

The four-argument `samplePose(model, animation, seconds, pose)` still works and uses fresh temporary storage. Pass a `PoseWorkspace` as the fifth argument for repeated sampling. A workspace owns its buffers and can move between owners. It holds no reference to a model or clock. Concurrent workers can share the immutable model, with each worker using its own workspace and output pose.

Each deformation clears the active node flags. The first transform track for a node starts from its authored translation, rotation and scale. A morph track writes the whole weight range for its node, including explicit zeros. Nodes without a morph track use the authored node weights, then the mesh defaults if the node has none. The sampler rebuilds world and joint matrices before reading them. With all weights zero, the vertex pass reads directly from the original mesh. Otherwise it takes one working copy before applying the first active morph. These rules also apply when seeking backwards, changing rigs or retrying after an exception. Ignore the output of a failed call until the next successful sample.

`scratch.bytes()` counts the retained capacities of the transform, weight, flag, world matrix and joint matrix vectors. It excludes the output pose, object bookkeeping, allocator overhead and GPU memory. For example, at exact capacity on x64, 66 nodes and 64 joint matrices with no morph weights need 11,026 bytes. Vectors can reserve more. Buffers grow on demand and retain capacity when a smaller rig is sampled. Call `scratch.clear()` to release that memory without invalidating the output. An empty or moved-from workspace reports zero bytes and can be reused.

Reuse both the workspace and the output across frames. A different number of mesh parts, a larger vertex array or the first color track can require output allocations. The internal `detail::sampleRenderPose` overload with a workspace skips deformation for a pure color clip and returns no vertex arrays. Use separate outputs for color-only and deforming clips when alternating these render paths.

### Renderer reuse and visibility

Each renderer reuses one pose workspace. The [profiler](profiling.md) reports its retained temporary buffer capacity in `poseScratchBytes`. The renderer releases these buffers when it retains no rig data or the caller clears the asset cache.

Within an asset, the renderer shares a pose across instances with the same clip and local time at the sampler's float precision. Playback still wraps or clamps in double precision before this conversion. A one-second loop and the same loop offset by a whole second can then share one evaluation at 1/60 s. Distinct adjacent float keys remain distinct.

Deforming animation requires bounds even for an instance outside the camera. If the first user of a newly sampled pose is hidden, the renderer checks later users before overwriting its single CPU pose buffer. It indexes eligible entities by path and clip on demand, then matches their sampled times. The visibility test includes the camera pupil, sun and local shadow faces. If a later user needs the pose, the renderer streams it once immediately. Otherwise the bounds suffice. A later reveal can require one additional evaluation to populate a missing vertex stream.

Dormant vertex streams share the 64 MiB grace budget for idle assets and last at most 120 additional scene preparations. This budget excludes live geometry, driver overhead and the retained rig used to compute bounds. An exposure with multiple temporal samples can perform several preparations for one output frame.

### Cinematic contact on animated surfaces

In 0.15, [Cinematic contact shading](lighting.md#cinematic-contact-shading) follows the visible pose in each camera view. A skinned or morphed mesh contributes depth at its deformed silhouette. For a `MASK` material, the same alpha test that reveals the surface determines where it can block ambient light. This includes alpha from an animated [base color factor](color-animation.md). A discarded texel leaves the surface behind it visible.

An opaque unlit object can block ambient light on a neighboring floor while its own painted color stays unchanged. Direct lights, emission and the color added by fog retain their contributions within HDR precision. A `BLEND` layer composites over the shaded scene without leaving a solid contact footprint. Each view resolves contact before transparency, shutter averaging and bloom.

The [contact controls](qa-exposure.md#cinematic-contact-controls-for-015) use moving plates and steps to isolate lighting and timing. The [animated mask test](../tests/qa-lens-poses.cpp) also combines a two-joint GLB, a morph and a material alpha key. At 0 and 0.75 seconds, analytic edges agree with the visible triangle outside a one-pixel margin. At 0.875 seconds the mask disappears, the floor matches the image without the mesh and picking returns the floor. Seeking back restores the earlier frame byte for byte. These checks passed on AMD and WARP. The estimate can only use geometry visible in the current view.

### Shared key times

The importer groups each clip's tracks by the GLB input accessor that holds their key times. It can reorder interleaved channels because each writes a different property on a node or material. Clip indices stay in file order. Each fresh pose performs one interval search per distinct input accessor. Two different accessors containing equal times still get separate searches.

For example, 64 joints referencing a single time array need one search per pose. Each channel still applies its own interpolation, tangents and value width. The current interval lives on the sampler's stack, so independent instances, reverse playback and out-of-order seeks share no mutable cursor. Grouping adds no retained index table or per-pose allocations. Sorting interleaved input uses up to 2 MiB of temporary indices at the node limit plus 16 KiB for color tracks. Skinning and morph deformation still process the affected vertices.

### Scene clock

`sampleTransforms` sets `Scene::sampleTime` even when there are no entity keys. `Runtime::step` and `Runtime::advance` set the clock after each completed physics tick. Partial ticks do not advance animation. The runtime divides the integer tick count by the fixed tick rate. When the rate changes, the next segment starts from the elapsed time with a correction for rounding in the previous sum. The sampled time is transient, so saving a scene preserves the clip settings without storing per-frame vertices or the playhead.

## Transform and file conventions

The loader follows the [Khronos glTF 2.0 skinning conventions](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#skins) and [animation interpolation rules](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#animations). Meridian uses DirectXMath row vectors. For a point `p`, morph displacements `d_i` and weights `m_i`, the skinned position before conversion to engine space is

```text
p_local = p + sum_i m_i d_i
p_world = [p_local, 1] sum_j w_j (inverseBind_j * jointWorld_j)
```

The inverse bind defaults to identity. The joint transforms already contain their parent chain. Multiplying a skinned vertex by its mesh node transform again would apply an extra transform. An unskinned primitive uses its own node's complete world transform.

The engine mirrors Z into its left-handed space and keeps the rest bounds as a fixed center and size. Every pose uses that same normalization, preserving authored travel. Actual deformed bounds drive frustum tests. Normals use the inverse transpose of the blended linear transform, implemented with signed cofactors and normalization. Tangents use its linear part followed by orthogonalization. If a deformed primitive has no supplied normals, Meridian constructs vertex normals from its triangles.

**Supported data**

- Hierarchical translation, quaternion rotation, scale and morph-weight tracks. Each channel can use step, linear or cubic spline interpolation. Linear rotations use shortest-arc spherical interpolation. Cubic tangents are multiplied by their key interval in seconds. Quaternion output is normalized.
- [Base color tracks](color-animation.md) support STEP, LINEAR and CUBICSPLINE for the complete linear RGBA vector. Color-only clips use the bind mesh in the renderer.
- Rotation and morph-weight tracks accept normalized integer keys. Signed byte and short minima both decode to exactly `-1` for dense data and sparse overrides. Floating-point morph weights can exceed the unit interval.
- Linear blend skinning with up to four joint and weight sets per vertex, giving up to 16 influences. Weight streams support floating-point or normalized unsigned 8-bit and 16-bit components. Joint indices support unsigned 8-bit and 16-bit streams.
- Position, normal and tangent morph deltas. Node defaults override mesh weights. Multiple targets can contribute at once. A skinned mesh applies its morphs before the joint transforms.
- Channels that reference the same input accessor share one validated time array. Sparse morphs with implicit zero base values store one 32-bit index and one three-component delta per changed vertex. An explicit base buffer still requires a full array.
- Scene settings allow speeds from `-100` to `100` and offsets within one day of zero.

## Import compatibility

Both model import and clip discovery check `extensionsRequired`. Meridian accepts `KHR_materials_unlit`, `KHR_materials_emissive_strength` and `KHR_texture_transform`. Unsupported required features appear by name in the import error. For example, a required clearcoat layer or animation pointer means the export depends on a feature Meridian cannot reproduce. Re-export using the supported material or node tracks. Removing a required declaration alone can lose detail.

Read `unsupportedExtensions` for the first 256 unsupported declarations in `extensionsUsed`, in file order. `unlistedExtensions` counts additional entries. Diagnostic labels show up to 128 printable ASCII bytes, replacing other bytes with a question mark. `skippedChannels` at the top level totals the optional animation channels dropped across all clips. The editor's import message identifies the first unsupported extension and any dropped channels. See [the three Blender exports](blender.md#three-export-checks) for verified examples.

An optional extension can accompany usable core data. Meridian uses the underlying metallic-roughness material, embedded PNG or JPEG, uncompressed geometry and supported animation channels. A Draco or meshopt alternative needs actual core mesh data in the GLB. The optional `KHR_animation_pointer` path for a material's whole base color factor is supported. Meridian skips other optional extension channels with no core target node, preserving the order of clips. A clip made entirely of such channels retains its index and samples the rest pose.

Use a single embedded binary buffer. Choose dense float positions, normals and tangents. Use float or normalized unsigned byte or short values for UVs and vertex colors. Texture maps can select UV set 0 or 1. Morph positions, normals and tangents require matching base attributes and float deltas. Keep the joints of every active skin in the selected scene. A declared skeleton node must contain all its joints in its subtree.

| Resource | Import limit per GLB |
| --- | --- |
| Encoded file | 256 MiB |
| Visible mesh data | 4,096 primitives, 4,000,000 vertices, 12,000,000 indices |
| Embedded textures | 8,192 pixels per side and 384 MiB of decoded RGBA8 data |
| Animation data | 384 MiB logical budget, 4,096 clips, 4,096 color targets per clip, 8,000,000 keys per input accessor |
| Hierarchy and skinning | 131,072 nodes, 65,536 joints per skin, 262,144 joint entries in total |
| Morph targets | 1,024 per primitive |

These budgets apply separately. Temporary decoding buffers, allocated capacity and GPU resources can increase peak memory.

**Current limits**

The sampler runs on the CPU. One model plays a single clip at a time. There is no retargeting, inverse-kinematics solver, blend graph, bone key editor or root-motion extraction. Animated reflections through zero scale can reverse face winding while the index buffer stays fixed. Use two-sided materials for those cases. Keep base mesh attributes and triangle index streams dense. Morph and animation streams may use sparse accessors. Compressed meshes and animation pointers to other properties remain unsupported.

## Reproduce the checks

```powershell
ctest --test-dir build -C Release -R 'rig|runtime|materials|cinematic|inspect-model|color|pose-workspace' --output-on-failure
.\build\out\Release\test-rig-render.exe --warp
.\build\out\Release\test-rig.exe --benchmark
.\build\out\Release\test-qa-rig-intervals.exe --benchmark
.\build\out\Release\test-qa-pose-workspace.exe --benchmark
```

The [workspace test](../tests/qa-pose-workspace.cpp) counts ordinary and over-aligned C++ allocations around individual samples. It requires zero allocation calls after warming the workspace and output, and observes a positive count with fresh storage. It also checks alternating rigs, sparse morph defaults, recovery after failed interpolation, move and clear operations, and two concurrent callers. On Linux, run `./build/out/test-qa-pose-workspace --benchmark` for a build directory named `build`. The optional benchmark measures 120 pairs of CPU poses at both 12,000 and 60,000 vertices, with 80 joints, two influences per vertex, a dense morph and animated color. It compares the two overloads in the same binary. Timings exclude loading, verification, GPU transfers and drawing.

The CPU tests generate numerical GLB inputs and exercise inverse binds, parent motion, handedness, morph-before-skin ordering, serialization and rejected inputs. They also cover one simulated hour at 120 Hz, alternating rates, adjacent single-precision keys, escaped labels and signed morph weights. Extension checks cover named errors, a pointer-only clip before a core clip and longer optional tracks surrounding a shorter core timeline. The compression fixtures place opaque alternative bytes beside core geometry and joint animation outputs. They check fallback behavior. They do not test a compression codec.

The render tests check object IDs, pixels, animated bounds, independent phases and the displacement of a cast shadow. Use `test-rig.exe --fixtures existing-empty-directory` to retain the three numerical GLBs for independent inspection. Existing files are protected.

`test-rig.exe --benchmark` compares one shared time array with 64 distinct arrays on the same 64-joint rigs. Each joint has two keys and each vertex has four influences. For both 12,000 and 60,000 vertices the test alternates which layout runs first at every timestamp. Each layout gets eight warm-ups and 120 measured poses. It reports median and 95th-percentile CPU times and retained rig bytes. After both timers stop, it compares the float bits of vertex positions, normals, tangents, handedness and pose bounds. A geometry mismatch fails the check. Timing has no pass threshold.

The December 30, 2026 Windows Release run for version 0.8 found zero differences across 8,640,000 paired vertex samples and 240 paired bounds. This earlier table compares two input layouts on the same sampler, before the workspace was introduced.

| Vertices | Input layout | Median CPU time | 95th percentile | Retained rig bytes |
| ---: | --- | ---: | ---: | ---: |
| 12,000 | 64 distinct | 0.55045 ms | 0.5955 ms | 1,171,911 |
| 12,000 | 1 shared | 0.54050 ms | 0.5886 ms | 1,169,895 |
| 60,000 | 64 distinct | 3.09095 ms | 3.4749 ms | 5,779,911 |
| 60,000 | 1 shared | 3.07210 ms | 3.4827 ms | 5,777,895 |

The 60,000-vertex median improved slightly while the 95th percentile rose slightly. These timings are specific to this run. Sharing decoded input arrays already saved 2,016 retained bytes per test rig before the interval optimization. A separate instrumented build counted 2,048 searches for 64 distinct inputs across 32 poses, 32 searches for one shared input and 96 for three interleaved inputs.

The independent `test-qa-rig-intervals.exe --benchmark` uses 128 tracks with 513 keys and only 96 vertices to make key lookup a larger fraction of the work. It measures batches of 64 poses. Both benchmarks time full CPU sampling, excluding import, GPU transfers and drawing. Differences on dense animation tracks can be much less visible on large meshes where vertex deformation dominates.

The [cinematic test](../tests/cinematic.cpp) renders a generated two-joint GLB into 18 frames at 320 × 180 and 24 fps on D3D11 WARP. It exports a temporary H.264 movie with silent AAC audio, opens it with Windows Media Foundation and checks the decoded frames and timestamps. The one-second clip runs at double speed, so frame 12 must return to the starting pose.

The reference triangle's first vertex stays at (−1, −1). The other two vertices start at (1, −1) and (−1, 1). Their vertical displacements at local clip time `t` are `2t` and `2t × 191/255`. The reference projects these coordinates at 30 pixels per unit independently of the animation sampler. A four-pixel grid tests the silhouette against both preview luma and decoded luma, excluding a narrow band near the edges to allow for rasterization and codec rounding.

On the December 29, 2026 Release run, all 11,007 reference probes matched both images. The largest frame-mean absolute luma error between rendered and decoded images was 0.1592 on an eight-bit scale. This verifies the software renderer and movie writer with the generated skin. Hardware playback, DCC export variants and interactive editor behavior require separate coverage.
