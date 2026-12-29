# GLB animation in Meridian

## Play a linked model

1. Export one self-contained glTF 2.0 binary file with uncompressed triangle meshes, embedded textures and animation channels. Keep the GLB beside its scene.
2. In **Scene**, import the GLB and select its hierarchy entry. Under **Model animation**, choose a named clip. **Rest pose** leaves the imported model at its original joint transforms and morph weights.
3. Set **Speed**, **Offset (s)** and **Loop clip**. Press **F5** to advance on the fixed simulation clock. Switch to **Cinematic** to scrub, preview and export. A model can keep its own independent entity transform track during a clip.
4. After re-exporting the GLB, choose **File > Reload linked visuals**. Clip references use zero-based file order, so verify the selection if the exporter rearranged the clips.

A scale of `1` runs at the authored rate. A speed of `0` holds one pose. To play a 2.5-second clip backwards once, choose speed `-1`, set the offset to `2.5` seconds and disable looping. The offset is the local clip time at scene time zero.

The engine evaluates `offset + speed * sceneTime` in seconds. Looping wraps to the half-open interval `[0, duration)`, including for negative time. GLB keys use single precision. If a looping sample rounds to the final key at that precision, it wraps to zero. The preceding representable time still plays normally. With looping disabled the engine holds the closest endpoint outside that interval. Clip duration is the latest key across the clip. A channel with a later first key or an earlier last key holds its corresponding endpoint until a new sample is available.

The timeline's **K** and **Shift + K** controls author [whole-object and camera keys](animation.md). Use a DCC package to change the skeleton, weight painting or the GLB's embedded animation keys. Physics colliders follow the entity transform. Individual bones and morph targets have no automatically generated colliders.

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
if (samplePose(model, entity.animation, scene.sampleTime, pose)) {
    // pose.vertices[k] replaces model.meshes[k].vertices for this draw.
    // pose.min and pose.max are in the original normalized model space.
}
```

Initialize COM on the importing thread for embedded images. `Model::rig` owns immutable local geometry, node data, inverse binds and clip tracks. Reuse a separate `Pose` per concurrent sampler. A rest-pose request returns `false` and leaves the scratch pose untouched. A missing or invalid clip raises an exception. Call `clipTime(model, animation, seconds)` to get a cache key for a specific rig and clip. `rigBytes(model)` counts logical data retained by the rig, excluding allocator overhead, temporary working sets and GPU resources.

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
- Rotation and morph-weight tracks accept normalized integer keys. Signed byte and short minima both decode to exactly `-1` for dense data and sparse overrides. Floating-point morph weights can exceed the unit interval.
- Linear blend skinning with up to four joint and weight sets per vertex, giving up to 16 influences. Weight streams support floating-point or normalized unsigned 8-bit and 16-bit components. Joint indices support unsigned 8-bit and 16-bit streams.
- Position, normal and tangent morph deltas. Node defaults override mesh weights. Multiple targets can contribute at once. A skinned mesh applies its morphs before the joint transforms.
- Channels that reference the same input accessor share one validated time array. Sparse morphs with implicit zero base values store one 32-bit index and one three-component delta per changed vertex. An explicit base buffer still requires a full array.
- Scene settings allow speeds from `-100` to `100` and offsets within one day of zero.

## Import compatibility

Both model import and clip discovery check `extensionsRequired`. Meridian accepts `KHR_materials_unlit`, `KHR_materials_emissive_strength` and `KHR_texture_transform`. Unsupported required features appear by name in the import error. For example, a required clearcoat layer or animation pointer means the export depends on a feature Meridian cannot reproduce. Re-export using the supported material or node tracks. Removing a required declaration alone can lose detail.

An optional extension can accompany usable core data. Meridian uses the underlying metallic-roughness material, embedded PNG or JPEG, uncompressed geometry and supported animation channels. A Draco or meshopt alternative needs actual core mesh data in the GLB. Meridian skips optional extension channels with no core target node, preserving the order of clips. A clip made entirely of such channels retains its index and samples the rest pose.

Use a single embedded binary buffer. Choose dense float positions, normals and tangents. Use float or normalized unsigned byte or short values for UVs and vertex colors. Texture maps can select UV set 0 or 1. Morph positions, normals and tangents require matching base attributes and float deltas. Keep the joints of every active skin in the selected scene. A declared skeleton node must contain all its joints in its subtree.

| Resource | Import limit per GLB |
| --- | --- |
| Encoded file | 256 MiB |
| Visible mesh data | 4,096 primitives, 4,000,000 vertices, 12,000,000 indices |
| Embedded textures | 8,192 pixels per side and 384 MiB of decoded RGBA8 data |
| Animation data | 384 MiB logical budget, 4,096 clips, 8,000,000 keys per input accessor |
| Hierarchy and skinning | 131,072 nodes, 65,536 joints per skin, 262,144 joint entries in total |
| Morph targets | 1,024 per primitive |

These budgets apply separately. Temporary decoding buffers, allocated capacity and GPU resources can increase peak memory.

**Current limits**

The sampler runs on the CPU. One model plays a single clip at a time. There is no retargeting, inverse-kinematics solver, blend graph, bone key editor or root-motion extraction. Animated reflections through zero scale can reverse face winding while the index buffer stays fixed. Use two-sided materials for those cases. Keep base mesh attributes and triangle index streams dense. Morph and animation streams may use sparse accessors. Compressed meshes and animation-pointer extensions are outside this loader.

## Reproduce the checks

```powershell
ctest --test-dir build -C Release -R 'rig|runtime|materials|cinematic' --output-on-failure
.\build\out\Release\test-rig-render.exe --warp
.\build\out\Release\test-rig.exe --benchmark
```

The CPU tests generate numerical GLB inputs and exercise inverse binds, parent motion, handedness, morph-before-skin ordering, serialization and rejected inputs. They also cover one simulated hour at 120 Hz, alternating rates, adjacent single-precision keys, escaped labels and signed morph weights. Extension checks cover named errors, a pointer-only clip before a core clip and longer optional tracks surrounding a shorter core timeline. The compression fixtures place opaque alternative bytes beside core geometry and joint animation outputs. They check fallback behavior. They do not test a compression codec.

The render tests check object IDs, pixels, animated bounds, independent phases and the displacement of a cast shadow. The benchmark times full CPU pose evaluation for 12,000 and 60,000 vertices after eight warm-ups. It excludes file decoding, GPU transfers, rendering and presentation. Use `test-rig.exe --fixtures existing-empty-directory` to retain the three numerical GLBs for independent inspection. Existing files are protected.

The [cinematic test](../tests/cinematic.cpp) renders a generated two-joint GLB into 18 frames at 320 × 180 and 24 fps on D3D11 WARP. It exports a temporary H.264 movie with silent AAC audio, opens it with Windows Media Foundation and checks the decoded frames and timestamps. The one-second clip runs at double speed, so frame 12 must return to the starting pose.

The reference triangle's first vertex stays at (−1, −1). The other two vertices start at (1, −1) and (−1, 1). Their vertical displacements at local clip time `t` are `2t` and `2t × 191/255`. The reference projects these coordinates at 30 pixels per unit independently of the animation sampler. A four-pixel grid tests the silhouette against both preview luma and decoded luma, excluding a narrow band near the edges to allow for rasterization and codec rounding.

On the December 29, 2026 Release run, all 11,007 reference probes matched both images. The largest frame-mean absolute luma error between rendered and decoded images was 0.1592 on an eight-bit scale. This verifies the software renderer and movie writer with the generated skin. Hardware playback, DCC export variants and interactive editor behavior require separate coverage.
